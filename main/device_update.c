#include "device_update.h"
#include "board_diagnostics.h"
#include "device_settings.h"
#include "device_power.h"
#include "device_transfers.h"
#include "device_wifi.h"
#include "fw_esp.h"
#include "fw_manual.h"
#include "fw_online.h"
#include "group_radio.h"
#include "esp_app_desc.h"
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

// LVGL owns the group, input and command mailbox. Only the worker touches
// the installer. Each overwritten tick repeats the latest command until its
// serial is acknowledged. Leaving can supersede even an unconsumed check.
typedef struct {
    uint64_t from;
    uint32_t membership;
    size_t n;
    uint8_t data[GROUP_MESSAGE_MAX];
} packet_t;
typedef enum { NONE, CHECK, LEAVE, DOWNLOAD, DEFER, RESTART } action_t;
typedef struct {
    uint64_t serial, nonce;
    action_t action;
    update_identity_t identity;
} command_t;
typedef struct {
    fw_environment_t env;
    command_t command;
    uint64_t self;
    uint32_t hold;
    bool healthy, safe;
} tick_t;
typedef struct {
    update_snapshot_t view;
    uint64_t acknowledged;
    uint32_t held;
} report_t;

static QueueHandle_t rx, tx, ticks;
static fw_install_t install;
static fw_peer_t peer;
static fw_manual_t service;
static atomic_int inputs;
static atomic_bool blocked;
static bool started_safe;
static command_t command;
static uint32_t hold, next_hold, membership, last_epoch;
static uint64_t last_group, peer_seed;
static bool last_radio;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static report_t report = {.view = {.progress = -1}};

static report_t read_report(void)
{
    portENTER_CRITICAL(&lock);
    report_t r = report;
    portEXIT_CRITICAL(&lock);
    return r;
}

void device_update_inputs_ready(bool ok) { atomic_store(&inputs, ok ? 1 : -1); }
bool device_update_block_input(void) { return atomic_load(&blocked); }

update_snapshot_t device_update_snapshot(void)
{
    report_t r = read_report();
    update_snapshot_t v = r.view;
#ifndef MTG_RELEASE_BUILD
    // A signed bench image can verify successfully and still be a development build.
    v.development = true;
#endif
    v.radio = device_wireless_enabled();
    if (r.acknowledged != command.serial) {
        v.busy = true;
        if (command.action == CHECK || command.action == LEAVE) {
            v.state = command.action == CHECK ? UPDATE_CHECKING : UPDATE_IDLE;
            // A rapid revisit must wait until Leave reaches the worker.
            v.draining = command.action == LEAVE;
            v.candidate = command.identity;
            v.internet_version = v.nearby_version = 0;
            v.source = UPDATE_NONE;
            v.failed_trial = 0;
            v.verification_failed = false;
            v.internet = v.nearby = SOURCE_IDLE;
        } else if (command.action == DOWNLOAD) {
            v.state = UPDATE_DOWNLOADING;
            v.progress = 0;
        } else {
            v.choice_failed = false;
            // Show activation immediately, even before the worker starts
            // reading the selected image. Keep its live percentage intact.
            if (command.action == RESTART) v.startup = UPDATE_BOOT_RESTART;
        }
    }
    return v;
}

bool device_update_choice_failed(void) { return device_update_snapshot().choice_failed; }
bool device_update_ready(void) { return device_update_snapshot().state == UPDATE_READY; }
uint32_t device_update_version(void)
{
    update_snapshot_t v = device_update_snapshot();
    return v.state == UPDATE_READY ? v.candidate.version : 0;
}
int device_update_progress(void) { return device_update_snapshot().progress; }

static void submit(action_t action, update_identity_t id)
{
    command = (command_t){.serial = command.serial + 1, .action = action, .identity = id};
}

uint64_t device_update_check(void)
{
    report_t r = read_report();
    update_state_t state = r.view.state;
    if (!device_wireless_enabled() || hold || !r.view.verified || r.view.draining || r.acknowledged != command.serial ||
        state == UPDATE_CHECKING || state == UPDATE_DOWNLOADING ||
        state == UPDATE_READY || state == UPDATE_DEFERRED) return 0;
    submit(CHECK, (update_identity_t){.ticket = command.serial + 1});
    const tracker_group_t *g = device_group();
    if (device_wireless_enabled() && g->saved.id && g->auth_tag)
        command.nonce = group_radio_nonce();
    return command.serial;
}

void device_update_leave(uint64_t ticket)
{
    update_snapshot_t v = device_update_snapshot();
    if (ticket && ticket == v.candidate.ticket &&
        (v.state == UPDATE_CHECKING || v.state == UPDATE_OFFER))
        submit(LEAVE, (update_identity_t){.ticket = ticket});
}

bool device_update_download(update_identity_t displayed)
{
    report_t r = read_report();
    if (!device_wireless_enabled() || hold || r.acknowledged != command.serial || r.view.state != UPDATE_OFFER ||
        !fw_identity_equal(&displayed, &r.view.candidate)) return false;
    submit(DOWNLOAD, displayed);
    return true;
}

bool device_update_choose(bool restart_now)
{
    report_t r = read_report();
    if (r.acknowledged != command.serial || !device_transfers_can_leave() ||
        (r.view.state != UPDATE_READY && !(restart_now && r.view.state == UPDATE_DEFERRED)))
        return false;
    // Latch before returning to the handoff owner, including during re-verification.
    if (restart_now) atomic_store(&blocked, true);
    submit(restart_now ? RESTART : DEFER, r.view.candidate);
    return true;
}

bool device_update_prepare_radio_off(void)
{
    report_t r = read_report();
    if (r.view.state == UPDATE_DISABLED) return true;
    if (!hold) {
        if (!r.view.verified || r.view.busy || r.acknowledged != command.serial ||
            uxQueueMessagesWaiting(tx) || uxQueueMessagesWaiting(rx)) return false;
        if (!++next_hold) ++next_hold;
        hold = next_hold;
    }
    return r.held == hold && !r.view.busy && !uxQueueMessagesWaiting(tx);
}

void device_update_release_radio(void) { hold = 0; }

// Stamp both queues before tick coalescing. Do not use the general settings
// generation, which also changes on unrelated edits and peer arrivals.
static uint32_t epoch(const tracker_group_t *g)
{
    bool radio = device_wireless_enabled();
    if (last_group != g->saved.id || last_epoch != g->membership || radio != last_radio) {
        last_group = g->saved.id;
        last_epoch = g->membership;
        last_radio = radio;
        ++membership;
    }
    return membership;
}

static void receive(void *ctx, uint64_t from, uint16_t topic, const uint8_t *data, size_t n)
{
    const tracker_group_t *g = device_group();
    // group_receive already authenticated the frame and admitted the sender.
    report_t r = read_report();
    if ((hold && r.held == hold) || topic != FW_PEER_TOPIC || !g->saved.id || !g->auth_tag || !from || !n ||
        n > GROUP_MESSAGE_MAX || !device_wireless_enabled() || !r.view.verified) return;
    packet_t p = {.membership = epoch(g), .from = from, .n = n};
    memcpy(p.data, data, n);
    xQueueSend(rx, &p, 0);
}

static bool send_packet(void *ctx, const uint8_t *data, size_t n)
{
    if (n > GROUP_MESSAGE_MAX - GROUP_TAG_SIZE) return false;
    packet_t p = {.membership = service.env.membership, .n = n};
    memcpy(p.data, data, n);
    return xQueueSend(tx, &p, 0) == pdTRUE;
}

void device_update_tick(uint32_t now, bool busy)
{
    if (!ticks) return;
    const tracker_group_t *g = device_group();
    bool radio = device_wireless_enabled();
    bool healthy = device_group_storage_ok() && device_transfers() && (!radio || device_group_radio_ok());
    bool safe = device_transfers_can_leave() && !busy;
    tick_t t = {
        .self = g->device, .safe = safe, .command = command, .hold = hold,
        // The radio service tolerates an in-flight start for ordinary work.
        // Trial confirmation must wait for the actual driver result.
        .healthy = healthy && (!radio || !device_group_radio_transitioning()),
        .env = {.now = now, .membership = epoch(g), .radio = radio && healthy,
                .grouped = g->saved.id && g->auth_tag, .handoff = !safe,
                .playing = lv_display_get_inactive_time(NULL) < 150},
    };
    t.env.permit = fw_online_permit(t.env.radio && safe && device_wifi_online());
    packet_t p;
    if (xQueueReceive(tx, &p, 0) == pdTRUE && safe && t.env.radio && t.env.grouped &&
        p.membership == t.env.membership)
        device_group_send(FW_PEER_TOPIC, p.data, p.n);
    xQueueOverwrite(ticks, &t);
}

// The last feed hashes the inactive slot on this worker. Show that phase
// between ticks. The next full report replaces the flag with the result.
static void verifying(void)
{
    portENTER_CRITICAL(&lock);
    report.view.verifying = true;
    portEXIT_CRITICAL(&lock);
}

static void read_progress(void *ctx, fw_read_t image, uint8_t percent)
{
    (void)ctx;
    // Downloads already have a separate verification indicator. Never
    // acquire LVGL here or wait for a frame before continuing the read.
    if (image == FW_READ_DOWNLOAD) return;
    update_boot_t stage = image == FW_READ_RUNNING ? UPDATE_BOOT_RUNNING :
                          image == FW_READ_STAGED ? UPDATE_BOOT_STAGED : UPDATE_BOOT_RESTART;
    portENTER_CRITICAL(&lock);
    report.view.startup = stage;
    report.view.startup_percent = percent;
    portEXIT_CRITICAL(&lock);
}

static void publish(uint64_t ack, uint32_t held, bool release_input)
{
    if (install.restarting) esp_restart();
    portENTER_CRITICAL(&lock);
    // A new Restart can latch as soon as its predecessor is acknowledged.
    // Never clear that new latch after publishing the acknowledgement.
    if (release_input) atomic_store(&blocked, false);
    int previous = report.view.progress;
    report = (report_t){.view = service.view, .acknowledged = ack, .held = held};
    portEXIT_CRITICAL(&lock);
    int pct = service.view.progress;
    if (pct >= 0 && (previous < 0 || pct / 25 != previous / 25))
        board_diagnostics_event(DIAG_FW_PROGRESS, pct);
}

static void execute(command_t c, bool safe)
{
    switch (c.action) {
    case CHECK: fw_manual_check(&service, c.identity.ticket, c.nonce); break;
    case LEAVE:
        // LVGL already matched the displayed ticket. If Back superseded a
        // pending Check again, also discard the previous, now invisible offer.
        fw_manual_leave(&service, service.view.candidate.ticket);
        break;
    case DOWNLOAD: fw_manual_download(&service, &c.identity); break;
    case DEFER:
    case RESTART: {
        bool same = install.record.candidate == c.identity.version &&
                    !memcmp(install.record.digest, c.identity.digest, sizeof c.identity.digest);
        bool saved = same && safe && (install.record.phase == FW_DEFERRED ?
            c.action == RESTART && fw_restart_deferred(&install, safe) :
            fw_choose(&install, c.action == RESTART, safe));
        service.view.choice_failed = !saved;
        break;
    }
    case NONE: break;
    }
}

static uint64_t ack;
static uint32_t held;

static void service_tick(tick_t t)
{
    if (held != t.hold) held = 0;
    if (held) t.env.radio = false;
    fw_manual_tick(&service, t.env);
    bool choosing = false;
    if (t.command.serial != ack) {
        execute(t.command, t.safe);
        ack = t.command.serial;
        choosing = t.command.action == RESTART || t.command.action == DEFER;
    }
    if (t.hold && !held && !service.view.busy) {
        fw_manual_leave(&service, service.view.candidate.ticket);
        fw_peer_reset(&peer);
        held = t.hold;
    }
    bool discard = held || !t.env.radio || !t.env.grouped;
    if (discard || (!t.env.handoff && !t.env.playing)) {
        packet_t p;
        for (unsigned j = 0; j < 4 && xQueueReceive(rx, &p, 0) == pdTRUE; ++j)
            if (!discard && p.membership == t.env.membership)
                fw_peer_receive(&peer, p.from, p.data, p.n);
    }
    fw_manual_refresh(&service);
    publish(ack, held, choosing);
}

static void worker(void *unused)
{
    tick_t t;
    int64_t start = esp_timer_get_time();
    do {
        if (xQueueReceive(ticks, &t, pdMS_TO_TICKS(250)) == pdTRUE &&
            atomic_load(&inputs) != 0 && (t.healthy || esp_timer_get_time() - start > 10000000)) break;
        if (esp_timer_get_time() - start > 30000000) {
            t = (tick_t){0};
            break;
        }
    } while (true);
    bool ok = fw_esp_start(&install, t.healthy && atomic_load(&inputs) == 1,
                           started_safe && t.safe, read_progress);
    install.on_verify = verifying;
    fw_peer_init(&peer, &install, t.self, send_packet, NULL);
    fw_peer_seed(&peer, peer_seed);
    fw_manual_init(&service, &install, &peer, esp_app_get_description()->version);
    service.view.missing_seal = fw_esp_missing_seal();
    publish(0, 0, true);
    if (!ok) {
        ESP_LOGW("firmware", "Updates unavailable: %s; no checks or forwarding",
                 service.view.missing_seal ? "no signed running manifest" : "boot verification failed");
        vTaskDelete(NULL);
        return;
    }
    for (;;) {
        if (xQueueReceive(ticks, &t, portMAX_DELAY) == pdTRUE) service_tick(t);
    }
}

void device_update_init(void)
{
    const esp_app_desc_t *desc = esp_app_get_description();
    memcpy(report.view.running, desc->version, sizeof desc->version);
    peer_seed = group_radio_nonce();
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
        report.view.state = UPDATE_DISABLED;
        atomic_store(&blocked, false);
        ESP_LOGE("firmware", "Worker unavailable");
        return;
    }
    device_group_listen_firmware(receive);
}
