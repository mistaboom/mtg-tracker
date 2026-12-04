#include "device_settings.h"
#include "board_display.h"
#include "esp_log.h"
#include "group_radio.h"
#include "device_wifi.h"
#include "wifi_sync.h"
#include "mbedtls/platform_util.h"
#include <stdlib.h>
#include <string.h>
#include "page_slide.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "ui_theme.h"
#include "device_transfers.h"
#include "fw_peer.h"

static const char *const TAG = "settings";
static const char *const ns = "mtg_settings", *const record = "group_v1";
static tracker_group_t group;
static wifi_sync_t wifi;

// The board nonce source uses RF entropy or temporarily enables the same
// ADC sampler as Dice. A zero result during a radio transition fails closed.
static bool random_bytes(void *ctx, uint8_t *p, size_t len)
{
    (void)ctx;
    while (len) {
        uint64_t x = group_radio_nonce();
        if (!x) return false;
        size_t take = len < sizeof(x) ? len : sizeof(x);
        memcpy(p, &x, take);
        mbedtls_platform_zeroize(&x, sizeof(x));
        p += take;
        len -= take;
    }
    return true;
}
static bool storage_ok, radio_ok, dirty[PREF_COUNT];
static uint32_t retry_at;
static bool retry_output;
static group_message_fn message_handler, firmware_handler;
static void *message_ctx;

static void deliver_message(void *ctx, uint64_t from, uint16_t topic, const uint8_t *bytes, size_t len)
{
    (void)ctx;
    if (topic == TRANSFER_TOPIC) {
        transfer_t *t = device_transfers();
        if (t) transfer_message(t, from, bytes, len);
        return;
    }
    if (topic == FW_PEER_TOPIC) {
        if (firmware_handler) firmware_handler(NULL, from, topic, bytes, len);
        return;
    }
    if (message_handler) message_handler(message_ctx, from, topic, bytes, len);
}

void device_group_listen_firmware(group_message_fn handler)
{
    firmware_handler = handler;
}

void device_group_listen(group_message_fn handler, void *ctx)
{
    message_handler = handler;
    message_ctx = ctx;
}

bool device_group_send(uint16_t topic, const uint8_t *bytes, size_t len)
{
    return topic != TRANSFER_TOPIC && group_send(&group, topic, bytes, len);
}

static bool set_theme(uint8_t id)
{
    if (mtg_theme_current() != id) page_slide_invalidate_snapshot();
    mtg_theme_select(id);
    return true;
}

static bool set_brightness(uint8_t value)
{
    esp_err_t err = board_display_set_brightness(value);
    if (err != ESP_OK) ESP_LOGW(TAG, "Applying brightness: %s", esp_err_to_name(err));
    return err == ESP_OK;
}

static bool set_font(uint8_t id)
{
    page_slide_invalidate_snapshot();
    mtg_font_select(id);
    return true;
}

static const preference_outputs_t outputs = {
    .set_theme = set_theme, .set_brightness = set_brightness, .set_font = set_font
};

static bool store_record(void *ctx, const uint8_t *bytes, size_t size)
{
    (void)ctx;
    if (!storage_ok) return false;
    nvs_handle_t handle;
    esp_err_t err = nvs_open(ns, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, record, bytes, size);
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    if (err == ESP_OK) return true;

    // A failed commit can already be durable. Resolve that case before
    // allowing a later Save to put forgotten credentials back into flash.
    size_t len = WIFI_STORE_MAX;
    uint8_t *check = malloc(len);
    esp_err_t read = check ? nvs_open(ns, NVS_READONLY, &handle) : ESP_FAIL;
    if (read == ESP_OK) {
        read = nvs_get_blob(handle, record, check, &len);
        nvs_close(handle);
    }
    bool installed = read == ESP_OK && len == size && !memcmp(check, bytes, size);
    if (check) {
        mbedtls_platform_zeroize(check, WIFI_STORE_MAX);
        free(check);
    }
    if (read != ESP_OK && read != ESP_ERR_NVS_NOT_FOUND) storage_ok = false;
    if (!installed) ESP_LOGW(TAG, "Saving settings failed (%s)", esp_err_to_name(err));
    return installed;
}

static void pending_output(void *ctx, uint16_t id, uint8_t value)
{
    (void)ctx;
    (void)value;
    for (unsigned i = 0; i < PREF_COUNT; ++i)
        if (pref_at(i)->id == id) dirty[i] = true;
}

static void apply_outputs(bool previewing_brightness)
{
    retry_output = false;
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        const preference_t *p = pref_at(i);
        if (!dirty[i] || (previewing_brightness && p->id == PREF_BRIGHTNESS)) continue;
        dirty[i] = !p->apply(&outputs, group_value(&group, p->id));
        retry_output |= dirty[i];
    }
}

void device_settings_load(void)
{
    uint8_t legacy[PREF_COUNT];
    uint8_t *blob = malloc(WIFI_STORE_MAX);
    bool known[PREF_COUNT] = {0};
    for (unsigned i = 0; i < PREF_COUNT; ++i) legacy[i] = pref_at(i)->default_value;
    nvs_handle_t handle;
    size_t len = 0;
    esp_err_t err = nvs_flash_init();
    if (!blob) err = ESP_FAIL;
    if (err == ESP_OK) err = nvs_open(ns, NVS_READONLY, &handle);
    if (err == ESP_OK) {
        len = WIFI_STORE_MAX;
        err = nvs_get_blob(handle, record, blob, &len);
        if (err == ESP_OK && !len) err = ESP_ERR_INVALID_RESPONSE;
        if (err != ESP_OK) len = 0;
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
            for (unsigned i = 0; i < PREF_COUNT; ++i) {
                const preference_t *p = pref_at(i);
                if (!p->legacy_key) continue;
                uint8_t v;
                esp_err_t read = nvs_get_u8(handle, p->legacy_key, &v);
                if (read == ESP_OK && p->valid(v)) {
                    known[i] = true;
                    legacy[i] = v;
                } else if (read != ESP_OK && read != ESP_ERR_NVS_NOT_FOUND) err = read;
            }
        }
        nvs_close(handle);
    } else if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    group_io_t io = {.send = group_radio_send, .store = store_record, .apply = pending_output,
                     .message = deliver_message};
    storage_ok = wifi_sync_init(&wifi, &group, group_radio_device_id(), io, random_bytes,
                                legacy, known, blob, len) && err == ESP_OK;
    if (blob) {
        mbedtls_platform_zeroize(blob, WIFI_STORE_MAX);
        free(blob);
    }
    if (!storage_ok) ESP_LOGW(TAG, "Could not load settings record; leaving flash intact");
    radio_ok = true;
    retry_output = false;
    for (unsigned i = 0; i < PREF_COUNT; ++i) dirty[i] = true;
}

// Retry a failed boot read before any explicit write. Never replace a group
// identity, counter, or unrelated saved value with a read-error fallback.
static bool ready_to_write(void)
{
    if (!storage_ok) device_settings_load();
    return storage_ok;
}

void device_settings_apply_saved(void)
{
    apply_outputs(false);
}

device_settings_t device_settings_get(void)
{
    return (device_settings_t){.brightness = group_value(&group, PREF_BRIGHTNESS),
                               .theme_id = group_value(&group, PREF_THEME),
                               .font_id = group_value(&group, PREF_FONT)};
}

bool device_settings_apply_brightness(uint8_t value)
{
    const preference_t *p = pref_find(PREF_BRIGHTNESS);
    return p->valid(value) && p->apply(&outputs, value);
}

bool device_settings_save(uint16_t id, uint8_t value)
{
    if (!ready_to_write() || !group_save(&group, id, value)) return false;
    // Brightness is already previewed by its editor. Apply the saved value
    // here too for non-editor callers and the case of a failed boot read.
    apply_outputs(false);
    return true;
}

bool device_settings_save_brightness(uint8_t v) { return device_settings_save(PREF_BRIGHTNESS, v); }
bool device_settings_save_theme(uint8_t v) { return device_settings_save(PREF_THEME, v); }
bool device_settings_save_font(uint8_t v) { return device_settings_save(PREF_FONT, v); }

const tracker_group_t *device_group(void) { return &group; }
bool device_group_radio_ok(void) { return radio_ok && group.device; }
bool device_group_storage_ok(void) { return storage_ok; }

bool device_group_create(void)
{
    if (!ready_to_write() || !group.device) return false;
    // Picker names are familiar and require no keyboard. The random ID is the
    // actual group identity, including when two tables use the same theme.
    return group_create(&group, group_radio_nonce(), mtg_theme_name(group_value(&group, PREF_THEME)));
}

void device_group_discover(bool enable)
{
    if (!enable || ready_to_write()) group_discover(&group, enable);
}

bool device_group_join(uint64_t id)
{
    return ready_to_write() && group_join(&group, id);
}

bool device_group_forget(void)
{
    if (!ready_to_write() || !device_transfers_can_leave() || !group_forget(&group)) return false;
    // The radio owner will detach the old station or restore the local profile.
    return true;
}

void device_settings_service(uint32_t now, bool previewing_brightness)
{
    // A restored reservation owns the UI, so Settings cannot initiate its
    // usual read retry. Recover transient group read failures here as well.
    static uint32_t last_read;
    transfer_t *t = device_transfers();
    // If a failed commit also failed readback, immediately discard the
    // ambiguous live membership. Only a successful reload can authorize it.
    if (!storage_ok && (group_active(&group) || wifi_selected(&wifi) ||
                        (transfer_locked(t) && now - last_read >= 2000))) {
        last_read = now;
        device_settings_load();
    }
    bool busy = transfer_locked(t);
    if (t) for (unsigned i = 0; i < GROUP_PEERS; ++i) busy |= t->offers[i].ready;
    const wifi_profile_t *selected = wifi.saved.disabled ? NULL : wifi_selected(&wifi);
    bool pairing = wifi.link.host && (wifi.link.status.state == PAIR_REQUEST ||
                                      wifi.link.status.state == PAIR_WAIT);
    radio_ok = group_radio_service(&group, now, selected, busy || pairing);
    group_tick(&group, now);
    if (storage_ok) device_transfers_tick(now);
    if (storage_ok && radio_ok) {
        selected = wifi.saved.disabled ? NULL : wifi_selected(&wifi);
        wifi_sync_tick(&wifi, now, selected && group_radio_online(selected), busy);
    }
    if (retry_output && (int32_t)(now - retry_at) < 0) return;
    apply_outputs(previewing_brightness);
    if (retry_output) retry_at = now + 1000;
}

void device_transfers_load(tracker_state_t *model)
{
    device_transfers_bind(&group, model);
}

const wifi_status_t *device_wifi_status(void) { return group_radio_status(); }

const wifi_network_t *device_wifi_saved(void)
{
    const wifi_profile_t *p = wifi_selected(&wifi);
    return p ? &p->network : NULL;
}

bool device_wifi_scan(void) { return group_radio_scan(); }

bool device_wifi_connect(const wifi_network_t *network, const char *password)
{
    return ready_to_write() && wifi_edit(&wifi, network, password);
}

bool device_wifi_enabled(void) { return !wifi.saved.disabled; }
bool device_wifi_online(void)
{
    return device_wifi_enabled() && group_radio_online(wifi_selected(&wifi));
}
bool device_wifi_off(void) { return ready_to_write() && wifi_enable(&wifi, false); }
bool device_wifi_resume(void) { return ready_to_write() && wifi_enable(&wifi, true); }
const pair_status_t *device_pair_status(void) { return &wifi.link.status; }

bool device_pair_decide(uint32_t generation, const char *digits)
{
    return storage_ok && wifi_decide(&wifi, generation, digits);
}
