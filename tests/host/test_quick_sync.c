#include "device_power.h"
#include "device_settings.h"
#include "group_sim.h"
#include "keyboard.h"
#include "nvs.h"
#include "quick_history.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

// The firmware owns one history service. Switching boards reloads the selected
// board's flash. Keep frames in flight across switches to test delayed delivery.
static sim_t air;
static unsigned board;
static bool wireless = true;
static struct {
    uint8_t bytes[4096];
    size_t size;
    unsigned writes;
} flash[2];
static quick_preset_t rows[QUICK_CHOICES];
static unsigned delivered;

const tracker_group_t *device_group(void) { return &air.node[board].group; }
transfer_t *device_transfers(void) { return &air.node[board].transfer; }
bool device_wireless_enabled(void) { return wireless; }

bool device_group_send(uint16_t topic, const uint8_t *data, size_t len)
{
    assert(topic == QUICK_TOPIC);
    return group_send(&air.node[board].group, topic, data, len);
}

esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *h)
{
    (void)name; (void)mode;
    *h = (int)board;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *size)
{
    (void)key;
    if (!flash[h].size) return ESP_ERR_NVS_NOT_FOUND;
    assert(*size >= flash[h].size);
    *size = flash[h].size;
    memcpy(out, flash[h].bytes, *size);
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *in, size_t size)
{
    (void)key;
    assert(size <= sizeof(flash[h].bytes));
    memcpy(flash[h].bytes, in, size);
    flash[h].size = size;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t h) { ++flash[h].writes; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }

static void select_board(unsigned i)
{
    board = i;
    quick_history_load();
}

static bool sign_frame(void *ctx, uint64_t source, const uint8_t *data, size_t len,
                       uint8_t tag[GROUP_TAG_SIZE])
{
    (void)ctx;
    static const wifi_sync_t paired = {.saved.key = {1, 2, 3}};
    return wifi_auth_tag(&paired, source, data, len, tag);
}

static void receive(void *ctx, uint64_t source, uint16_t topic, const uint8_t *data, size_t len)
{
    assert(ctx == &air.node[board] && topic == QUICK_TOPIC);
    ++delivered;
    quick_history_receive(source, data, len);
}

static void table(void)
{
    sim_init(&air, 2);
    assert(group_create(&air.node[0].group, 123, "Table"));
    group_discover(&air.node[1].group, true);
    sim_run(&air, 3000);
    assert(group_join(&air.node[1].group, 123));
    sim_run(&air, 3000);
    for (unsigned i = 0; i < 2; ++i) {
        tracker_group_t *g = &air.node[i].group;
        assert(group_peer_count(g) == 1);
        g->auth_tag = sign_frame;
        g->io.authenticated_topic = 1; // The firmware topic already occupies this slot.
        g->io.authenticated_extra = QUICK_TOPIC;
        g->io.message = receive;
    }
    select_board(0);
}

static sim_frame_t broadcast(const tracker_record_t *active)
{
    sim_run(&air, 200);
    quick_history_tick(device_group()->now, active);
    assert(air.pending == 1);
    sim_frame_t f = sim_take(&air, 0);
    assert(group_frame_topic(f.bytes, f.len, QUICK_TOPIC));
    return f;
}

static tracker_record_t choice(unsigned count, unsigned index)
{
    tracker_record_t r;
    assert(quick_history_choices(rows) == count && index < count);
    assert(quick_restore(&r, rows + index));
    assert(r.quantity == 1 && !r.power_modifier && !r.toughness_modifier);
    return r;
}

static const tracker_record_t human = {.mode = TRACK_CREATURE, .name = "Human", .base_power = 2,
    .base_toughness = 2, .quantity = 4, .power_modifier = 3, .toughness_modifier = 3};
static const tracker_record_t empty = {0};

static void live_edits(void)
{
    tracker_record_t r = human;
    sim_frame_t plain = broadcast(&r);
    assert(tracker_add_marker(&r, "Haste", MARK_ABILITY));
    assert(tracker_add_counters(&r, "Haste", 2));
    sim_frame_t edited = broadcast(&r);
    sim_frame_t gone = broadcast(&empty);
    select_board(1);

    sim_frame_t bad = edited;
    bad.len -= GROUP_TAG_SIZE;
    sim_deliver(&air, &bad);
    bad = edited;
    bad.bytes[bad.len - 1] ^= 1;
    sim_deliver(&air, &bad);
    bad = edited;
    bad.source += 2;
    sim_deliver(&air, &bad);
    assert(!delivered && !quick_history_choices(rows) && group_peer_count(device_group()) == 1);

    sim_deliver(&air, &plain);
    assert(!choice(1, 0).used);
    sim_deliver(&air, &edited);
    sim_deliver(&air, &edited);
    r = choice(1, 0);
    assert(r.used == 1 && r.base_power == 2 && !strcmp(r.name, "Human"));
    assert(tracker_find_marker(&r, "Haste", MARK_ABILITY) == 0);
    sim_deliver(&air, &gone);
    sim_deliver(&air, &edited); // An older delayed edit cannot restore the withdrawn suggestion.
    assert(!quick_history_choices(rows));
    select_board(1);
    sim_deliver(&air, &edited);
    assert(choice(1, 0).used == 1);
    // Keep ordinary group traffic flowing while the suggestion heartbeat stops.
    sim_run(&air, 10000);
    assert(group_peer_count(device_group()) == 1);
    assert(!quick_history_choices(rows) && !flash[1].writes);

    sim_deliver(&air, &edited);
    assert(choice(1, 0).used == 1);
    sim_connect(&air, 0, 1, false);
    sim_run(&air, 10000);
    assert(!group_peer_count(device_group()) && !quick_history_choices(rows));
    sim_connect(&air, 0, 1, true);
    sim_run(&air, 3000);
    assert(!quick_history_choices(rows));
}

static void history_and_clear(void)
{
    select_board(0);
    assert(quick_history_remember(&human, NULL));
    sim_frame_t live = broadcast(&human);
    sim_frame_t recent = broadcast(&human);
    select_board(1);
    tracker_record_t treasure = {.mode = TRACK_NONCREATURE, .name = "Treasure"};
    assert(quick_history_remember(&treasure, NULL));
    sim_deliver(&air, &live);
    sim_deliver(&air, &recent);
    unsigned writes = flash[1].writes;
    sim_deliver(&air, &recent);
    assert(flash[1].writes == writes && quick_history_choices(rows) == 2);
    select_board(1);
    assert(!strcmp(choice(2, 0).name, "Treasure")); // Concurrent edits break ties by writer.
    assert(!strcmp(choice(2, 1).name, "Human"));

    // Clear on one board with its radio off. A correctly signed but truncated
    // higher-generation entry must not wipe the other board's valid history.
    wireless = false;
    assert(quick_history_clear());
    select_board(1);
    assert(!quick_history_choices(rows));
    wireless = true;
    sim_frame_t clear = broadcast(&empty);
    assert(quick_history_remember(&treasure, NULL));
    sim_frame_t fresh = broadcast(&empty);
    enum { GROUP_MESSAGE_HEADER = GROUP_FRAME_MAX - GROUP_MESSAGE_MAX };
    assert(fresh.len > GROUP_MESSAGE_HEADER + GROUP_TAG_SIZE);
    assert(device_group_send(QUICK_TOPIC, fresh.bytes + GROUP_MESSAGE_HEADER,
                             fresh.len - GROUP_MESSAGE_HEADER - GROUP_TAG_SIZE - 1));
    sim_frame_t malformed = sim_take(&air, 0);
    select_board(0);
    unsigned before = delivered;
    sim_deliver(&air, &malformed);
    assert(delivered == before + 1 && !strcmp(choice(1, 0).name, "Human"));
    sim_deliver(&air, &clear);
    select_board(0);
    assert(!quick_history_choices(rows));
    sim_deliver(&air, &fresh);
    assert(!strcmp(choice(1, 0).name, "Treasure"));
    select_board(1);
    sim_deliver(&air, &recent);
    assert(!strcmp(choice(1, 0).name, "Treasure"));
}

static void join_after_clear(void)
{
    select_board(0);
    assert(quick_history_clear());
    sim_frame_t previous = broadcast(&empty);
    memset(&flash[1], 0, sizeof(flash[1]));
    select_board(1);
    uint64_t table_id = air.node[1].group.saved.id;
    air.node[1].group.saved.id = 0;
    assert(quick_history_remember(&human, NULL));
    air.node[1].group.saved.id = table_id;
    sim_deliver(&air, &previous);
    select_board(1);
    assert(!strcmp(choice(1, 0).name, "Human"));
    select_board(0);
    assert(quick_history_clear());
    sim_frame_t later = broadcast(&empty);
    select_board(1);
    sim_deliver(&air, &later);
    assert(!quick_history_choices(rows));
}

static void ability_ids(void)
{
    // A catalog collision would restore a different spelling or reject the entry.
    for (size_t i = 0; i < vocabulary_count; ++i) {
        const vocabulary_t *v = vocabulary + i;
        if (!(v->actions & (VOC_ABILITY | VOC_CREATURE_ABILITY))) continue;
        tracker_record_t r = human, restored;
        quick_preset_t p;
        if (v->actions & VOC_ABILITY_NUMBER) assert(tracker_add_numbered_ability(&r, v->name, 3));
        else assert(tracker_add_marker(&r, v->name, MARK_ABILITY));
        assert(quick_capture(&p, &r) && quick_restore(&restored, &p));
        assert(restored.used == 1 && !strcmp(restored.markers[0].name, v->name));
        assert(restored.markers[0].kind == r.markers[0].kind && restored.markers[0].amount == r.markers[0].amount);
    }
}

int main(void)
{
    ability_ids();
    table();
    live_edits();
    history_and_clear();
    join_after_clear();
    puts("Quick sharing, authentication, active edits, expiry, persistent merge and offline clear passed");
}
