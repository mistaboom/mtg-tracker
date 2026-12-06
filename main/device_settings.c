#include "device_settings.h"
#include "device_power_service.h"
#include "board_display.h"
#ifdef ESP_PLATFORM
#include "board_preference_clock.h"
#endif
#include "esp_log.h"
#include "group_radio.h"
#include "device_wifi.h"
#include "device_update.h"
#include "esp_system.h"
#include "wifi_sync.h"
#include "mbedtls/platform_util.h"
#include <stdlib.h>
#include <string.h>
#include "page_slide.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "ui_theme.h"
#include "device_transfers.h"
#include "quick_history.h"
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
    if (topic == QUICK_TOPIC) {
        quick_history_receive(from, bytes, len);
        return;
    }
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
    return device_wireless_enabled() && topic != TRANSFER_TOPIC && group_send(&group, topic, bytes, len);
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

// Power, Dice and idle play sample committed policy in their service ticks.
// A preference callback must never bypass the shutdown interlocks.
static bool defer_power(uint8_t value) { (void)value; return true; }

static const preference_outputs_t outputs = {
    .set_theme = set_theme, .set_brightness = set_brightness, .set_font = set_font,
    .set_radio = defer_power, .set_motion = defer_power, .set_timeout = defer_power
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
        uint8_t value = p->id == PREF_RADIO ? group_radio_enabled(&group) : group_value(&group, p->id);
        dirty[i] = !p->apply(&outputs, value);
        retry_output |= dirty[i];
    }
}

// A driver may still accept a queued packet after channel setup failed.
// Such sends cannot establish a usable discovery window for a lone sender.
static bool send_when_ready(void *ctx, const uint8_t *data, size_t size)
{
    return radio_ok && !group_radio_transitioning() && group_radio_send(ctx, data, size);
}

void device_settings_load(void)
{
    uint8_t legacy[PREF_COUNT];
    uint8_t *blob = malloc(WIFI_STORE_MAX);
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
                    legacy[i] = v;
                } else if (read != ESP_OK && read != ESP_ERR_NVS_NOT_FOUND) err = read;
            }
        }
        nvs_close(handle);
    } else if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    group_io_t io = {.send = send_when_ready, .store = store_record, .apply = pending_output,
                     .message = deliver_message, .authenticated_topic = FW_PEER_TOPIC,
                     .authenticated_extra = QUICK_TOPIC};
#ifdef ESP_PLATFORM
    io.edit_time = board_preference_time;
#endif
    storage_ok = wifi_sync_init(&wifi, &group, group_radio_device_id(), io, random_bytes,
                                legacy, blob, len) && err == ESP_OK;
#ifdef ESP_PLATFORM
    board_preference_clock_service(&wifi);
#endif
    if (blob) {
        mbedtls_platform_zeroize(blob, WIFI_STORE_MAX);
        free(blob);
    }
    if (!storage_ok) ESP_LOGW(TAG, "Could not load settings record; leaving flash intact");
    device_power_bind(&group);
    radio_ok = true;
    retry_output = false;
    for (unsigned i = 0; i < PREF_COUNT; ++i) dirty[i] = true;
}

// Retry a failed boot read before any explicit write. Never replace a group
// identity, counter, or unrelated saved value with a read-error fallback.
bool device_settings_ready_to_write(void)
{
    if (!storage_ok) device_settings_load();
    return storage_ok;
}

void device_settings_apply_saved(void)
{
    apply_outputs(false);
}

static uint8_t requested(uint16_t id)
{
    if (id == PREF_RADIO && group.saved.radio_local_off) return 0;
    return group_value(&group, id);
}

device_settings_t device_settings_get(void)
{
    return (device_settings_t){.brightness = group_value(&group, PREF_BRIGHTNESS),
                               .theme_id = group_value(&group, PREF_THEME),
                               .font_id = group_value(&group, PREF_FONT),
                               .radio = requested(PREF_RADIO),
                               .motion = group_value(&group, PREF_MOTION),
                               .timeout_minutes = group_value(&group, PREF_TIMEOUT)};
}

static size_t draft_index(const device_settings_draft_t *draft, uint16_t id)
{
    size_t i = 0;
    while (i < draft->count && draft->edits[i].id != id) ++i;
    return i;
}

uint8_t device_draft_value(const device_settings_draft_t *draft, uint16_t id)
{
    size_t i = draft_index(draft, id);
    return i < draft->count ? draft->edits[i].value : requested(id);
}

bool device_draft_dirty(const device_settings_draft_t *draft)
{
    for (size_t i = 0; i < draft->count; ++i) {
        group_edit_t edit = draft->edits[i];
        // An unreadable boot record has fallback values only. An explicit
        // selection must remain savable when the record becomes readable.
        if (!storage_ok || edit.value != requested(edit.id)) return true;
    }
    return false;
}

bool device_draft_set(device_settings_draft_t *draft, uint16_t id, uint8_t value)
{
    const preference_t *p = pref_find(id);
    if (!p || !p->valid(value)) return false;
    size_t i = draft_index(draft, id);
    if (storage_ok && value == requested(id)) {
        if (i < draft->count) draft->edits[i] = draft->edits[--draft->count];
    } else {
        draft->edits[i] = (group_edit_t){id, value};
        if (i == draft->count) ++draft->count;
    }
    return true;
}

bool device_draft_save(device_settings_draft_t *draft, bool local_radio_off)
{
    if (!device_settings_save_edits(draft->edits, draft->count, local_radio_off)) return false;
    draft->count = 0;
    return true;
}

bool device_settings_apply_brightness(uint8_t value)
{
    const preference_t *p = pref_find(PREF_BRIGHTNESS);
    return p->valid(value) && p->apply(&outputs, value);
}

bool device_settings_save(uint16_t id, uint8_t value)
{
    return device_settings_save_edits(&(group_edit_t){id, value}, 1, false);
}

bool device_settings_save_edits(const group_edit_t *edits, size_t count, bool local_radio_off)
{
    if (!device_settings_ready_to_write()) return false;
    uint64_t previous_clock = group.saved.clock;
    if (!group_save_edits(&group, edits, count, local_radio_off)) return false;
    device_power_saved(local_radio_off && group.saved.id && group.saved.clock != previous_clock);
    // Brightness is already previewed by its editor. Apply the saved value
    // here too for non-editor callers and the case of a failed boot read.
    apply_outputs(false);
    return true;
}

bool device_settings_reset_preferences(void)
{
    group_edit_t defaults[PREF_COUNT];
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        const preference_t *p = pref_at(i);
        defaults[i] = (group_edit_t){p->id, p->default_value};
    }
    return device_settings_save_edits(defaults, PREF_COUNT, false);
}

static const char *restart_blocker(bool erase_settings)
{
    if (!device_transfers_can_leave() || transfer_needs_radio(device_transfers(), lv_tick_get()))
        return "Finish transfers and try again";
    update_snapshot_t v = device_update_snapshot();
    if (device_update_block_input() || v.busy || v.verifying || v.draining ||
        v.state == UPDATE_STARTING || v.state == UPDATE_CHECKING || v.state == UPDATE_DOWNLOADING ||
        v.state == UPDATE_READY || (erase_settings && v.state == UPDATE_DEFERRED))
        return "Finish updates and try again";
    return NULL;
}

const char *device_power_off_blocker(void)
{
    return restart_blocker(false);
}

const char *device_factory_reset(void)
{
    // Preserve boot selection, signed images, update policy and diagnostics.
    // Settings, group keys, Wi-Fi, play, receipts and history all share ns.
    const char *blocked = restart_blocker(true);
    if (blocked) return blocked;
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK) return "Cannot open storage";
    esp_err_t err = nvs_erase_all(h);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) return "Reset failed. Retry";
    esp_restart();
    return NULL;
}

bool device_settings_save_brightness(uint8_t v) { return device_settings_save(PREF_BRIGHTNESS, v); }
bool device_settings_save_theme(uint8_t v) { return device_settings_save(PREF_THEME, v); }
bool device_settings_save_font(uint8_t v) { return device_settings_save(PREF_FONT, v); }

const tracker_group_t *device_group(void) { return &group; }
bool device_group_radio_ok(void) { return radio_ok && group.device; }
bool device_group_radio_transitioning(void) { return group_radio_transitioning(); }
bool device_group_storage_ok(void) { return storage_ok; }

// A retry can recover a local Off override. Check the radio gate against
// that recovered state before starting a scan or changing membership.
static bool wireless_ready(void)
{
    return device_settings_ready_to_write() && device_wireless_enabled();
}

bool device_group_create(void)
{
    if (!wireless_ready() || !group.device) return false;
    // Picker names are familiar and require no keyboard. The random ID is the
    // actual group identity, including when two tables use the same theme.
    if (!group_create(&group, group_radio_nonce(), mtg_theme_name(group_value(&group, PREF_THEME)))) return false;
#ifdef ESP_PLATFORM
    board_preference_clock_created(&wifi);
#endif
    return true;
}

void device_group_discover(bool enable)
{
    if (!enable || wireless_ready()) group_discover(&group, enable);
}

bool device_group_join(uint64_t id)
{
    return wireless_ready() && group_join(&group, id);
}

bool device_group_forget(void)
{
    // Leaving is a local edit even when the radio is off.
    if (!device_settings_ready_to_write() || (!group.saved.id && !group.saved.joining) ||
        !device_transfers_can_leave() || !group_forget(&group)) return false;
    // The radio owner will detach the old station or restore the local profile.
    return true;
}

static bool pairing_active(void)
{
    pair_state_t state = wifi.link.status.state;
    return group.saved.joining || wifi.link.session || state == PAIR_REQUEST ||
           state == PAIR_WAIT || state == PAIR_COMPARE;
}

bool device_group_off_available(void)
{
    return storage_ok && device_wireless_enabled() && group_power_off_available(&group);
}

bool device_group_off_start(uint32_t now)
{
    return device_group_off_available() && group_power_off_start(&group, group_radio_nonce(), now);
}

bool device_group_off_retry(uint32_t now)
{
    return device_group_off_available() && group_power_off_retry(&group, now);
}

bool device_group_off_finish(void)
{
    return group_power_off_finish(&group);
}

void device_group_off_cancel(void)
{
    group_power_off_cancel(&group);
}

void device_group_off_failed(void)
{
    if (group_power_off_status(&group).state == GROUP_SHUTDOWN_DONE)
        group_power_off_failed(&group);
}

group_shutdown_status_t device_group_off_service(uint32_t now, bool busy)
{
    if (!device_group_off_available()) {
        group_power_off_cancel(&group);
        return (group_shutdown_status_t){0};
    }
    group_shutdown_status_t status = group_power_off_status(&group);
    if (status.state == GROUP_SHUTDOWN_IDLE) return status;
    busy |= pairing_active() || device_power_off_blocker() != NULL;
    group_power_off_tick(&group, now, busy, group_radio_nonce);
    return group_power_off_status(&group);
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
    if (device_wireless_enabled()) {
        bool busy = transfer_locked(t);
        if (t) for (unsigned i = 0; i < GROUP_PEERS; ++i) busy |= t->offers[i].ready;
        const wifi_profile_t *selected = wifi.saved.disabled ? NULL : wifi_selected(&wifi);
        // Incoming requests and replies are timestamped during the drain,
        // before group_tick runs its periodic work.
        group.now = now;
        radio_ok = group_radio_service(&group, now, selected, busy || (wifi.link.host && pairing_active()));
        group_tick(&group, now);
        if (storage_ok) device_transfers_tick(now);
        // A restored Join needs true entropy to generate its pairing code.
        // Starting it during driver handover would permanently fail the attempt.
        if (storage_ok && radio_ok && !group_radio_transitioning()) {
            selected = wifi.saved.disabled ? NULL : wifi_selected(&wifi);
            wifi_sync_tick(&wifi, now, selected && group_radio_online(selected), busy);
        }
    }
    // Recheck after inbound traffic. A new reservation, pairing or revision
    // received during the drain takes precedence over this tick's shutdown.
    device_power_service(now, pairing_active());
    if (!device_wireless_enabled()) {
        bool failed;
        bool stopped = group_radio_suspend(&failed);
        device_power_stopped(stopped, failed);
        radio_ok = !failed;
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

bool device_wifi_scan(void) { return wireless_ready() && group_radio_scan(); }

bool device_wifi_connect(const wifi_network_t *network, const char *password)
{
    return wireless_ready() && wifi_edit(&wifi, network, password);
}

bool device_wifi_enabled(void) { return !wifi.saved.disabled; }
bool device_wifi_online(void)
{
    return device_wireless_enabled() && device_wifi_enabled() && group_radio_online(wifi_selected(&wifi));
}
bool device_wifi_forget_networks(void)
{
    return device_settings_ready_to_write() && wifi_forget_networks(&wifi);
}
bool device_wifi_off(void) { return wireless_ready() && wifi_enable(&wifi, false); }
bool device_wifi_resume(void) { return wireless_ready() && wifi_enable(&wifi, true); }
const pair_status_t *device_pair_status(void) { return &wifi.link.status; }

bool device_pair_decide(uint32_t generation, const char *digits)
{
    return device_wireless_enabled() && storage_ok && wifi_decide(&wifi, generation, digits);
}
