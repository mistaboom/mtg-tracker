#include "device_transfers.h"
#include "device_update.h"
#include "device_settings.h"
#include "transfer_codec.h"
#include "group_radio.h"
#include "esp_log.h"
#include "nvs.h"
#include <stdlib.h>
#include <string.h>

static const char *const ns = "mtg_settings", *const key = "transfer_v1";
static transfer_t *engine;
static tracker_state_t *play;
static bool loaded;
// Attach this local display choice to the current game object. Reset and
// replacement already create fresh IDs, and old game records stay readable.
static const char *const hidden_key = "hidden_object";
static uint64_t hidden_object;
static uint64_t logged_offer;
static uint32_t last_report;
static bool logged_complete;

static bool read_game(uint8_t *data, size_t *len)
{
    nvs_handle_t h;
    *len = TRANSFER_STORE_MAX;
    esp_err_t err = nvs_open(ns, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_blob(h, key, data, len);
        nvs_close(h);
        if (err == ESP_OK) return *len != 0;
    }
    *len = 0;
    return err == ESP_ERR_NVS_NOT_FOUND;
}

static bool write_game(void *ctx, const uint8_t *data, size_t len)
{
    transfer_t *t = ctx;
    // Fail closed even if LVGL cannot allocate the activation overlay.
    // A new reservation or claim cannot go on air before its durable write.
    if (device_update_block_input() && !transfer_locked(t)) return false;
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_blob(h, key, data, len);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) return true;

    // A failed flash operation may still have installed the new blob. Resolve
    // it before allowing a conflicting decision (especially a sender Cancel).
    size_t n;
    uint8_t *check = malloc(TRANSFER_STORE_MAX);
    bool read = check && read_game(check, &n);
    bool installed = read && len == n && !memcmp(check, data, n);
    if (!installed) {
        bool unchanged = read && (t->durable
            ? n == transfer_encode(t->blob, &t->saved) && !memcmp(check, t->blob, n)
            : !n);
        t->uncertain = !unchanged;
        ESP_LOGW("transfers", "Game write failed (%s), restart required: %d",
                 esp_err_to_name(err), t->uncertain);
    }
    free(check);
    return installed;
}

void device_transfers_bind(tracker_group_t *group, tracker_state_t *model)
{
    play = model;
    logged_offer = 0;
    // Large buffers belong on the heap (PSRAM on this board), off the radio
    // and LVGL stacks. Reuse the allocation across simulated cold starts.
    if (!engine) engine = malloc(sizeof(*engine));
    uint8_t *data = malloc(TRANSFER_STORE_MAX);
    size_t len;
    loaded = engine && data && read_game(data, &len) &&
             transfer_init(engine, group, model, group_radio_nonce(), write_game, engine, data, len);
    free(data);
    if (!loaded) ESP_LOGW("transfers", "Cannot load game record. Keeping storage intact.");

    hidden_object = 0;
    nvs_handle_t h;
    if (loaded && engine->durable && nvs_open(ns, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(hidden_object);
        if (nvs_get_blob(h, hidden_key, &hidden_object, &n) != ESP_OK || n != sizeof(hidden_object))
            hidden_object = 0;
        nvs_close(h);
    }
}

transfer_t *device_transfers(void)
{
    return loaded ? engine : NULL;
}

bool device_transfers_can_leave(void)
{
    return loaded && !engine->uncertain && !transfer_locked(engine);
}

bool device_tracker_name_hidden(void)
{
    return loaded && hidden_object == engine->saved.object && tracker_has_creature_sections(&play->active);
}

bool device_tracker_set_name_hidden(bool hidden)
{
    if (!loaded || (hidden && !tracker_has_creature_sections(&play->active))) return false;
    uint64_t object = hidden ? engine->saved.object : 0;
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_blob(h, hidden_key, &object, sizeof(object));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) return false;
    hidden_object = object;
    return true;
}

bool device_tracker_save(bool new_object)
{
    if (loaded) return transfer_edit(engine, new_object);
    if (play) tracker_reset(play);
    return false;
}

// Keep retries quiet and report what the local radio actually accepted.
// A receiver can confirm delivery only through the normal claim and receipt.
void device_transfers_tick(uint32_t now)
{
    if (!loaded) return;
    transfer_tick(engine, now);
    const transfer_saved_t *s = &engine->saved;
    if (s->phase != TRANSFER_OFFERING || engine->uncertain) return;
    bool first = logged_offer != s->key.id;
    bool complete = engine->queued_parts == (1u << s->selection.used) - 1;
    if (!first && complete == logged_complete && now - last_report < 30000) return;
    if (first) {
        for (unsigned i = 0; i < s->selection.used; ++i) {
            const counter_item_t *item = &s->selection.items[i];
            ESP_LOGI("transfers", "%s reserved %u of %u", item->name, (unsigned)item->amount,
                     (unsigned)counter_available(&s->model.active, item->name));
        }
    }
    logged_offer = s->key.id;
    logged_complete = complete;
    last_report = now;
    ESP_LOGI("transfers", "Awaiting claim, peers %u, queued %u, failed %u, all parts queued %s",
             group_peer_count(engine->group), (unsigned)engine->queued, (unsigned)engine->failed,
             complete ? "yes" : "no");
}
