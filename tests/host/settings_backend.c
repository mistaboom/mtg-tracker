#include "settings_backend.h"
#include "counter_transfer.h"
#include "board_display.h"
#include "group_radio.h"
#include "wifi_sync.h"

static wifi_sync_t peer_wifi;
static wifi_status_t radio_status;
static wifi_profile_t station;
static bool requested;
static uint32_t scan_start;
#include "dice_entropy.h"
#include "lvgl.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <assert.h>
#include <stdbool.h>
#include <string.h>

int test_panel_brightness = 100;
esp_err_t test_panel_error, test_settings_read_error, test_settings_write_error;
unsigned test_settings_commits, test_restarts;
static bool erase_pending;

void esp_restart(void) { ++test_restarts; }
bool test_radio_starting, test_radio_failed;
esp_err_t test_error_after_commit;

// Each key keeps its pre-commit value so a failed Save can be followed by a
// simulated power cycle without accidentally persisting the failed write.
typedef struct {
    const char *name;
    int value;
    int pending;
} fake_key_t;

static fake_key_t keys[] = {{"brightness", -1, -1}, {"theme", -1, -1}};
static bool namespace_exists, handle_open;
static int open_mode;
typedef struct {
    uint8_t data[TRANSFER_STORE_MAX], pending[TRANSFER_STORE_MAX];
    size_t len, pending_len;
} fake_blob_t;
static fake_blob_t blobs[4];

static fake_blob_t *find_blob(const char *key)
{
    if (!strcmp(key, "hidden_object")) return &blobs[3];
    if (!strcmp(key, "recents_v1")) return &blobs[2];
    if (!strcmp(key, "transfer_v1")) return &blobs[1];
    assert(!strcmp(key, "group_v1"));
    return &blobs[0];
}

void test_settings_backend_reset(void)
{
    assert(!handle_open);
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
        keys[i].value = keys[i].pending = -1;
    }
    namespace_exists = false;
    memset(blobs, 0, sizeof(blobs));
    test_radio_disconnect();
    wifi_sync_reset(&peer_wifi);
    radio_status = (wifi_status_t){0};
    station = (wifi_profile_t){0};
    requested = false;
    test_panel_brightness = 100;
    test_panel_error = test_settings_read_error = test_settings_write_error = ESP_OK;
    test_settings_commits = test_restarts = 0;
    test_radio_starting = test_radio_failed = false;
    test_error_after_commit = ESP_OK;
}

esp_err_t board_display_set_brightness(uint8_t percent)
{
    assert(percent <= 100);
    if (test_panel_error == ESP_OK) test_panel_brightness = percent;
    return test_panel_error;
}

esp_err_t nvs_flash_init(void)
{
    return ESP_OK;
}

esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *out)
{
    assert(!handle_open && strcmp(name, "mtg_settings") == 0);
    assert(mode == NVS_READONLY || mode == NVS_READWRITE);
    if (mode == NVS_READONLY && !namespace_exists) return ESP_ERR_NVS_NOT_FOUND;
    namespace_exists = handle_open = true;
    open_mode = mode;
    *out = 1;
    return ESP_OK;
}

static fake_key_t *find_key(nvs_handle_t handle, const char *key)
{
    assert(handle == 1 && handle_open);
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
        if (strcmp(keys[i].name, key) == 0) return &keys[i];
    }
    return NULL;
}

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *out)
{
    fake_key_t *entry = find_key(handle, key);
    if (test_settings_read_error != ESP_OK) return test_settings_read_error;
    if (!entry || entry->value < 0) return ESP_ERR_NVS_NOT_FOUND;
    *out = (uint8_t)entry->value;
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value)
{
    fake_key_t *entry = find_key(handle, key);
    assert(entry && open_mode == NVS_READWRITE);
    entry->pending = value;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *len)
{
    assert(handle_open && h == 1);
    fake_blob_t *b = find_blob(key);
    if (test_settings_read_error != ESP_OK) return test_settings_read_error;
    if (!b->len) return ESP_ERR_NVS_NOT_FOUND;
    if (!out || *len < b->len) return ESP_FAIL;
    memcpy(out, b->data, b->len);
    *len = b->len;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *data, size_t len)
{
    assert(handle_open && h == 1 && open_mode == NVS_READWRITE);
    fake_blob_t *b = find_blob(key);
    assert(len && len <= sizeof(b->data));
    memcpy(b->pending, data, len);
    b->pending_len = len;
    return ESP_OK;
}

esp_err_t nvs_erase_all(nvs_handle_t handle)
{
    assert(handle == 1 && handle_open && open_mode == NVS_READWRITE);
    erase_pending = true;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    assert(handle == 1 && handle_open && open_mode == NVS_READWRITE);
    ++test_settings_commits;
    if (test_settings_write_error != ESP_OK) return test_settings_write_error;
    if (erase_pending) {
        memset(blobs, 0, sizeof(blobs));
        for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i)
            keys[i].value = keys[i].pending = -1;
        erase_pending = false;
    }
    for (unsigned i = 0; i < sizeof(blobs) / sizeof(*blobs); ++i) {
        fake_blob_t *b = &blobs[i];
        if (!b->pending_len) continue;
        memcpy(b->data, b->pending, b->pending_len);
        b->len = b->pending_len;
    }
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
        if (keys[i].pending >= 0) keys[i].value = keys[i].pending;
    }
    return test_error_after_commit;
}

void nvs_close(nvs_handle_t handle)
{
    erase_pending = false;
    assert(handle == 1 && handle_open);
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) keys[i].pending = -1;
    handle_open = false;
    for (unsigned i = 0; i < sizeof(blobs) / sizeof(*blobs); ++i) blobs[i].pending_len = 0;
}

// A board-facing adapter for native LVGL journeys. Copy peer frames and drain
// them on the simulated UI task, including replies generated during a send.
enum { AIR_DEPTH = 32 };
static tracker_group_t *peers[GROUP_PEERS];
static unsigned peer_count, rx_count;
static bool active;
static struct { uint64_t from; size_t size; uint8_t bytes[GROUP_FRAME_MAX]; } rx[AIR_DEPTH];

uint64_t group_radio_device_id(void) { return UINT64_C(0x0288aabbccdd); }
uint64_t group_radio_nonce(void) { static uint64_t next = UINT64_C(0x8370ac0192a64129); return next++; }

bool test_radio_active(void) { return active; }

static bool group_radio_set_active(bool on)
{
    if (!on) rx_count = 0;
    dice_entropy_radio(on ? RADIO_ON : RADIO_OFF);
    active = on;
    return true;
}

void test_radio_connect(tracker_group_t *peer)
{
    assert(peer && peer_count < GROUP_PEERS);
    peers[peer_count++] = peer;
}

void test_radio_disconnect(void)
{
    peer_count = rx_count = 0;
}

bool group_radio_send(void *ctx, const uint8_t *data, size_t size)
{
    (void)ctx;
    if (!active) return false;
    for (unsigned i = 0; i < peer_count; ++i)
        group_receive(peers[i], group_radio_device_id(), data, size);
    return true;
}

bool test_radio_broadcast(void *ctx, const uint8_t *data, size_t size)
{
    tracker_group_t *peer = ctx;
    assert(peer && size <= GROUP_FRAME_MAX);
    if (!active || rx_count == AIR_DEPTH) return false;
    rx[rx_count].from = peer->device;
    rx[rx_count].size = size;
    memcpy(rx[rx_count++].bytes, data, size);
    return true;
}

static void group_radio_drain(tracker_group_t *g)
{
    for (unsigned i = 0; i < peer_count; ++i) {
        group_tick(peers[i], lv_tick_get());
        if (peers[i] == peer_wifi.group) wifi_sync_tick(&peer_wifi, lv_tick_get(), false, false);
    }
    // Broadcasts between simulated peers also reach the board. Deliver here
    // so a reply can append another frame without re-entering its sender.
    for (unsigned i = 0; i < rx_count; ++i) {
        group_receive(g, rx[i].from, rx[i].bytes, rx[i].size);
        for (unsigned j = 0; j < peer_count; ++j)
            if (peers[j]->device != rx[i].from)
                group_receive(peers[j], rx[i].from, rx[i].bytes, rx[i].size);
    }
    rx_count = 0;
}

wifi_status_t *test_wifi_radio(void) { return &radio_status; }
const wifi_status_t *group_radio_status(void) { return &radio_status; }

void test_wifi_finish(network_state_t state)
{
    radio_status.scanning = false;
    radio_status.state = state;
    radio_status.channel = station.network.channel;
    strcpy(radio_status.ip, state == NET_ONLINE ? "192.0.2.8" : "");
    ++radio_status.generation;
}

bool group_radio_scan(void)
{
    scan_start = lv_tick_get();
    radio_status.scanning = true;
    radio_status.scan_error = false;
    radio_status.unnamed_count = radio_status.unsupported_count = radio_status.outside_count = 0;
    ++radio_status.generation;
    return true;
}

bool group_radio_online(const wifi_profile_t *p)
{
    return p && requested && radio_status.state == NET_ONLINE && !memcmp(p, &station, sizeof(*p));
}

bool group_radio_service(tracker_group_t *g, uint32_t now, const wifi_profile_t *p, bool busy)
{
    if (test_radio_starting) return true;
    if (test_radio_failed) return false;
    if (radio_status.scanning && (busy || now - scan_start >= 12000)) {
        radio_status.scan_error = true;
        test_wifi_finish(radio_status.state);
    }
    if (!!p != requested || (p && memcmp(&station, p, sizeof(*p)))) {
        requested = p != NULL;
        station = p ? *p : (wifi_profile_t){0};
        test_wifi_finish(p ? NET_CONNECTING : NET_OFF);
    }
    group_radio_set_active(group_active(g) || requested || radio_status.scanning);
    if (active) group_radio_drain(g);
    return true;
}

// A real second private engine for touch journeys. Only the board reboots
// here. The peer's local store is a scratch copy for enabling the fixture.
static uint8_t peer_record[WIFI_STORE_MAX];
static size_t peer_len;

static bool peer_store(void *ctx, const uint8_t *data, size_t n)
{
    (void)ctx;
    assert(n <= sizeof(peer_record));
    memcpy(peer_record, data, n);
    peer_len = n;
    return true;
}

static bool peer_random(void *ctx, uint8_t *p, size_t n)
{
    (void)ctx;
    static uint32_t x = 1;
    while (n--) {
        x = x * 1664525u + 1013904223u;
        *p++ = x >> 24;
    }
    return true;
}

void test_pair_host(tracker_group_t *g)
{
    group_saved_t saved = g->saved;
    assert(saved.id);
    g->io.store = peer_store;
    assert(wifi_sync_init(&peer_wifi, g, g->device, g->io, peer_random, NULL, NULL, 0));
    assert(group_create(g, saved.id, saved.name));
    wifi_sync_tick(&peer_wifi, lv_tick_get(), false, false);
}

void test_pair_guest(tracker_group_t *g)
{
    assert(g->saved.joining);
    g->io.store = peer_store;
    assert(group_checkpoint(g));
    assert(wifi_sync_init(&peer_wifi, g, g->device, g->io, peer_random, NULL, peer_record, peer_len));
    wifi_sync_tick(&peer_wifi, lv_tick_get(), false, false);
}

const char *test_pair_code(void) { return peer_wifi.link.status.code; }

bool test_pair_approve(const char *digits)
{
    return wifi_decide(&peer_wifi, peer_wifi.link.status.generation, digits);
}

bool test_wifi_matches(const char *password)
{
    return requested && !strcmp(station.password, password);
}

void test_pair_network(const wifi_network_t *net, const char *password)
{
    assert(wifi_edit(&peer_wifi, net, password));
    // Simulate DHCP on the peer, even while the board is asleep.
    unsigned pending = rx_count;
    wifi_sync_tick(&peer_wifi, lv_tick_get(), true, false);
    if (!peer_count) rx_count = pending;
}

bool group_radio_transitioning(void) { return test_radio_starting; }

bool group_radio_suspend(bool *failed)
{
    *failed = false;
    if (requested || radio_status.scanning || radio_status.state != NET_OFF) {
        requested = false;
        station = (wifi_profile_t){0};
        test_wifi_finish(NET_OFF);
    }
    return group_radio_set_active(false);
}
