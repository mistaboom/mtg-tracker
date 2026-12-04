#include "device_update.h"
#include "board_diagnostics.h"
#include "device_settings.h"
#include "device_transfers.h"
#include "fw_esp.h"
#include "fw_peer.h"
#include "fw_online.h"
#include "device_wifi.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <string.h>

// The LVGL owner alone touches the group and handoff engines. All signature,
// flash and installer operations run on a low priority worker. Queue overflow
// is packet loss, never a wait for the UI or a new task per peer.
typedef struct {
    uint64_t group, from;
    size_t n;
    uint8_t data[GROUP_MESSAGE_MAX];
} packet_t;
typedef struct {
    uint64_t group, self;
    uint32_t now;
    bool busy, healthy, safe, playing;
    unsigned permit;
} tick_t;
static QueueHandle_t rx, tx, ticks;
static fw_install_t install;
static fw_peer_t peer;
static uint64_t worker_group;
static atomic_int inputs, progress = -1, choice;
static atomic_uint prompt;
static atomic_bool blocked, choice_failed;
static bool started_safe;
enum { NONE, DEFER, RESTART };

void device_update_inputs_ready(bool ok) { atomic_store(&inputs, ok ? 1 : -1); }
bool device_update_block_input(void) { return atomic_load(&blocked); }
bool device_update_choice_failed(void) { return atomic_load(&choice_failed); }
bool device_update_ready(void) { return atomic_load(&prompt) != 0; }
uint32_t device_update_version(void) { return atomic_load(&prompt); }
int device_update_progress(void) { return atomic_load(&progress); }

bool device_update_choose(bool restart_now)
{
    // Called on the same owner as transfer_send/claim. Latch before releasing
    // the UI task, including while the worker rechecks the staged image.
    if (!device_update_ready() || !device_transfers_can_leave()) return false;
    if (atomic_load(&choice) != NONE) return true;
    atomic_store(&choice_failed, false);
    if (restart_now) atomic_store(&blocked, true);
    atomic_store(&choice, restart_now ? RESTART : DEFER);
    return true;
}

static void receive(void *ctx, uint64_t from, uint16_t topic, const uint8_t *data, size_t n)
{
    const tracker_group_t *g = device_group();
    if (topic != FW_PEER_TOPIC || !g->saved.id || !from || !n || n > GROUP_MESSAGE_MAX) return;
    for (unsigned j = 0; j < GROUP_PEERS; ++j) {
        if (g->peers[j].id != from || g->peers[j].reserved) continue;
        packet_t p = {.group = g->saved.id, .from = from, .n = n};
        memcpy(p.data, data, n);
        xQueueSend(rx, &p, 0);
        break;
    }
}

static bool send_packet(void *ctx, const uint8_t *data, size_t n)
{
    if (n > GROUP_MESSAGE_MAX) return false;
    packet_t p = {.group = worker_group, .n = n};
    memcpy(p.data, data, n);
    return xQueueSend(tx, &p, 0) == pdTRUE;
}

void device_update_tick(uint32_t now, bool busy)
{
    if (!ticks) return;
    const tracker_group_t *g = device_group();
    bool safe = device_transfers_can_leave();
    tick_t t = {
        .now = now, .self = g->device, .group = g->saved.id, .safe = safe,
        // Give active touches and page gestures a quiet interval between
        // flash batches. This is a pause, not a lost network permit.
        .playing = lv_display_get_inactive_time(NULL) < 150,
        .busy = busy || !safe || !device_group_radio_ok(),
        .healthy = device_group_storage_ok() && device_transfers() && device_group_radio_ok(),
    };
    t.permit = fw_online_permit(!t.busy && t.healthy && device_wifi_online());
    // Group reconciliation and counter traffic have already run this tick.
    packet_t p;
    if (xQueueReceive(tx, &p, 0) == pdTRUE && !t.busy && t.group && p.group == t.group)
        device_group_send(FW_PEER_TOPIC, p.data, p.n);
    xQueueOverwrite(ticks, &t);
}

static void publish(void)
{
    if (install.restarting) esp_restart();
    atomic_store(&prompt, install.healthy && install.record.phase == FW_READY ?
                          install.record.candidate : 0);
    int pct = fw_progress(&install);
    int previous = atomic_exchange(&progress, pct);
    if (pct >= 0 && (previous < 0 || pct / 25 != previous / 25))
        board_diagnostics_event(DIAG_FW_PROGRESS, pct);
}

static void worker(void *unused)
{
    tick_t t;
    int64_t start = esp_timer_get_time();
    // Require a live UI timer after input registration and time for a grouped
    // radio to start. Never wait forever on the touch retry loop.
    do {
        if (xQueueReceive(ticks, &t, pdMS_TO_TICKS(250)) == pdTRUE &&
            atomic_load(&inputs) != 0 && (t.healthy || esp_timer_get_time() - start > 10000000)) break;
        if (esp_timer_get_time() - start > 30000000) {
            t = (tick_t){0};
            break;
        }
    } while (true);
    bool ok = fw_esp_start(&install, t.healthy && atomic_load(&inputs) == 1,
                           started_safe && t.safe && !t.busy);
    publish();
    atomic_store(&blocked, false);
    if (!ok) {
        ESP_LOGE("firmware", "Boot checks failed, updates disabled until next boot");
        vTaskDelete(NULL);
        return;
    }
    fw_peer_init(&peer, &install, t.self, send_packet, NULL);
    for (;;) {
        if (xQueueReceive(ticks, &t, portMAX_DELAY) != pdTRUE) continue;
        int action = atomic_load(&choice);
        if (action != NONE) {
            bool saved = fw_choose(&install, action == RESTART, t.safe);
            atomic_store(&choice_failed, !saved);
            if (!saved)
                ESP_LOGW("firmware", "Choice could not be committed");
            publish();
            atomic_store(&blocked, false);
            atomic_store(&choice, NONE);
        }
        bool pulling = peer.downloading;
        if (worker_group != t.group) {
            if (pulling) board_diagnostics_fw(DIAG_SRC_PEER, DIAG_UPDATE_CANCELLED);
            pulling = false;
            fw_peer_reset(&peer);
            worker_group = t.group;
        }
        if (worker_group && !t.busy && !t.playing && t.healthy) {
            packet_t p;
            for (unsigned j = 0; j < 4 && xQueueReceive(rx, &p, 0) == pdTRUE; ++j)
                if (p.group == worker_group) fw_peer_receive(&peer, p.from, p.data, p.n);
            fw_peer_tick(&peer, t.now);
        }
        if (!pulling && peer.downloading)
            board_diagnostics_fw(DIAG_SRC_PEER, DIAG_UPDATE_START);
        if (pulling && !peer.downloading)
            board_diagnostics_fw(DIAG_SRC_PEER, install.record.phase == FW_READY ?
                                 DIAG_UPDATE_STAGED : DIAG_UPDATE_CANCELLED);
        fw_online_tick(&install, t.now, t.permit, t.playing, (uint32_t)t.self);
        publish();
    }
}

void device_update_init(void)
{
    started_safe = device_transfers_can_leave();
    atomic_store(&blocked, started_safe);
    rx = xQueueCreateWithCaps(4, sizeof(packet_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    tx = xQueueCreateWithCaps(1, sizeof(packet_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ticks = xQueueCreate(1, sizeof(tick_t));
    if (!rx || !tx || !ticks || xTaskCreate(worker, "firmware", 10240, NULL, 1, NULL) != pdPASS) {
        if (rx) vQueueDeleteWithCaps(rx);
        if (tx) vQueueDeleteWithCaps(tx);
        if (ticks) vQueueDelete(ticks);
        ticks = NULL;
        atomic_store(&blocked, false);
        ESP_LOGE("firmware", "Worker unavailable");
        return;
    }
    device_group_listen_firmware(receive);
}
