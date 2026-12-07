// Step the real LVGL mailbox and worker independently. The HTTPS and peer
// suites exercise transport. Feed the signed fixture through the real
// installer and inspect the published snapshot during flash readback.
#include <assert.h>
#include <stdio.h>
void esp_restart(void);
#include "../../main/device_update.c"
#include "fw_fixtures.h"

static tracker_group_t group = {.device = 1};
static bool radio = true, safe = true, starting, failed;
static uint32_t now;
static unsigned checks, downloads, resets, selections;
static FILE *image;

const tracker_group_t *device_group(void) { return &group; }
bool device_wireless_enabled(void) { return radio; }
bool device_group_radio_ok(void) { return radio && !failed; }
bool device_group_radio_transitioning(void) { return starting; }
bool device_group_storage_ok(void) { return true; }
bool device_wifi_online(void) { return radio; }
uint64_t group_radio_nonce(void) { return 123; }
transfer_t *device_transfers(void) { static transfer_t t; return &t; }
bool device_transfers_can_leave(void) { return safe; }
void device_group_listen_firmware(group_message_fn fn) { assert(fn); }
bool device_group_send(uint16_t topic, const uint8_t *bytes, size_t n) { assert(0); return false; }
void board_diagnostics_fw(diagnostic_source_t s, diagnostic_update_t r) {}
void board_diagnostics_event(diagnostic_event_t e, uint32_t value) {}
int64_t esp_timer_get_time(void) { return (int64_t)now * 1000; }
void esp_restart(void) { assert(device_update_block_input()); ++resets; }
const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t app = {.version = "1"};
    return &app;
}
static fw_read_progress_fn progress;
bool fw_esp_start(fw_install_t *f, bool ok, bool can_leave, fw_read_progress_fn notify)
{
    assert(ok && can_leave && notify);
    assert(device_update_block_input() && device_update_snapshot().startup == UPDATE_BOOT_WAIT);
    progress = notify;
    return false;
}
bool fw_esp_missing_seal(void) { return true; }

// Only the one-slot overwrite queue carries traffic in this ungrouped test.
struct test_queue { size_t size; bool full; uint8_t bytes[sizeof(packet_t) + sizeof(tick_t)]; };
QueueHandle_t xQueueCreate(unsigned depth, size_t size)
{
    static struct test_queue q[3];
    static unsigned next;
    assert(next < 3 && size <= sizeof q[0].bytes);
    q[next].size = size;
    return &q[next++];
}
unsigned uxQueueMessagesWaiting(QueueHandle_t q) { return q->full; }
int xQueueOverwrite(QueueHandle_t q, const void *p)
{
    memcpy(q->bytes, p, q->size);
    q->full = true;
    return pdTRUE;
}
int xQueueSend(QueueHandle_t q, const void *p, TickType_t wait)
{
    assert(!wait);
    return !q->full && xQueueOverwrite(q, p);
}
int xQueueReceive(QueueHandle_t q, void *p, TickType_t wait)
{
    assert(!wait || (q == ticks && q->full));
    if (!q->full) return 0;
    memcpy(p, q->bytes, q->size);
    q->full = false;
    return pdTRUE;
}
int xTaskCreate(void (*fn)(void *), const char *name, unsigned stack, void *arg,
                unsigned priority, TaskHandle_t *handle) { assert(fn == worker); return pdPASS; }
void vTaskDelete(TaskHandle_t task) {}

static enum { IDLE_JOB, LOOKUP_JOB, IMAGE_JOB } job;
static bool complete, corrupt, rejected;
unsigned fw_online_permit(bool allowed) { return allowed; }
bool fw_online_busy(void) { return job != IDLE_JOB; }
bool fw_online_start(unsigned permit, const fw_manifest_t *approved)
{
    assert(permit && !fw_online_busy());
    if (approved) {
        assert(fw_same_image(approved, &v2));
        job = IMAGE_JOB;
        ++downloads;
    } else {
        job = LOOKUP_JOB;
        ++checks;
    }
    return true;
}
bool fw_online_tick(fw_install_t *f, unsigned permit, bool playing, fw_result_t *r, fw_manifest_t *m)
{
    if (!job || (!complete && permit)) return false;
    if (!permit) *r = HTTP_CANCELLED;
    else if (job == LOOKUP_JOB) {
        *m = v2;
        *r = HTTP_FOUND;
    } else if (rejected) {
        rejected = false;
        *r = HTTP_REJECTED;
    } else {
        assert(fw_offer(f, &v2));
        rewind(image);
        uint8_t bytes[FW_CHUNK];
        while (f->writing) {
            size_t n = fread(bytes, 1, sizeof bytes, image);
            assert(n && !device_update_snapshot().verifying);
            if (!fw_feed(f, f->offset, bytes, n)) break;
        }
        if (f->record.phase != FW_READY) {
            rejected = true;
            return false; // HTTPS completion arrives on a later tick
        }
        *r = HTTP_STAGED;
    }
    job = IDLE_JOB;
    complete = false;
    return true;
}

static bool manifest(void *ctx, bool running, fw_manifest_t *m)
{
    assert(!running);
    *m = v2;
    return true;
}
static bool read_slot(void *ctx, bool running, uint32_t pos, uint8_t *dst, size_t n)
{
    update_snapshot_t v = device_update_snapshot();
    if (install.writing) {
        assert(v.state == UPDATE_DOWNLOADING && v.verifying && !v.verification_failed);
        assert(v.progress < 100 && v.candidate.version == 2 && !device_update_ready());
        assert(v.startup == UPDATE_BOOT_WAIT && !v.startup_percent);
    } else {
        assert(!v.verifying && device_update_block_input());
        assert(v.startup == UPDATE_BOOT_RESTART && v.startup_percent == 100 * pos / fw_length(&v2));
    }
    if (running || fseek(image, pos, SEEK_SET) || fread(dst, 1, n, image) != n) return false;
    if (corrupt && !pos) dst[0] ^= 1;
    return true;
}
static bool ok(void *ctx) { return true; }
static bool write_slot(void *ctx, const uint8_t *bytes, size_t n) { return true; }
static void cancel(void *ctx) { assert(corrupt); }
static bool seal(void *ctx, const fw_manifest_t *m) { return device_update_snapshot().verifying; }
static bool inspect(void *ctx, bool running, uint32_t v, uint32_t n)
{
    assert(device_update_snapshot().startup_percent < 100);
    return !running && v == 2 && n == fw_length(&v2);
}
static bool save(void *ctx, const fw_record_t *r) { return true; }
static bool select_slot(void *ctx)
{
    assert(device_update_snapshot().startup_percent == 100);
    ++selections;
    return true;
}

static update_snapshot_t step(void)
{
    // Simulate a slow worker. Only the newest tick survives.
    device_update_tick(++now, false);
    device_update_tick(++now, false);
    tick_t t;
    assert(xQueueReceive(ticks, &t, 0));
    service_tick(t);
    return device_update_snapshot();
}

static update_identity_t offer(void)
{
    uint64_t ticket = device_update_check();
    assert(ticket && !device_update_check());
    assert(step().state == UPDATE_CHECKING);
    assert(!device_update_check() && !device_update_prepare_radio_off());
    complete = true;
    update_snapshot_t v = step();
    assert(v.state == UPDATE_OFFER && v.candidate.ticket == ticket && v.candidate.version == 2);
    return v.candidate;
}

int main(int argc, char **argv)
{
    assert(argc == 2 && (image = fopen(argv[1], "rb")));
    device_update_init();
#ifdef MTG_RELEASE_BUILD
    const bool development = false;
#else
    const bool development = true;
#endif
    assert(device_update_snapshot().development == development);
    device_update_inputs_ready(true);

    // Startup is provisionally usable for ordinary service, but must not
    // confirm a trial before the driver reports success. Saved Off does
    // not require a driver at boot, even for a deferred local restart.
    tick_t t;
    starting = true;
    device_update_tick(++now, false);
    assert(xQueueReceive(ticks, &t, 0) && !t.healthy && t.env.radio);
    starting = false;
    failed = true;
    device_update_tick(++now, false);
    assert(xQueueReceive(ticks, &t, 0) && !t.healthy && !t.env.radio);
    radio = false;
    device_update_tick(++now, false);
    assert(xQueueReceive(ticks, &t, 0) && t.healthy && !t.env.radio);
    radio = true;
    failed = false;
    device_update_tick(++now, false);
    worker(NULL); // unsigned startup returns without entering the service loop
    update_snapshot_t v = device_update_snapshot();
    assert(v.development == development);
    assert(v.state == UPDATE_DISABLED && v.missing_seal && !v.verified && !strcmp(v.running, "1"));
    assert(!device_update_block_input() && v.startup == UPDATE_BOOT_WAIT && !v.startup_percent);
    assert(!device_update_check() && !device_update_version() && device_update_prepare_radio_off());

    // Start a new signed simulation with the shared ephemeral fixture key.
    install = (fw_install_t){.healthy = true, .running = v1, .record.accepted = 1,
        .on_verify = install.on_verify, .failed_trial = 3,
        .io = {.capacity = 16384, .manifest = manifest, .read = read_slot, .inspect = inspect,
               .begin = ok, .write = write_slot, .finish = ok, .abort = cancel, .seal = seal,
               .save = save, .select = select_slot, .read_progress = progress}};
    fw_manual_init(&service, &install, &peer, "1");
    assert(step().state == UPDATE_IDLE);
    assert(!device_update_prepare_radio_off() && !device_update_check());
    step();
    assert(device_update_prepare_radio_off() && !device_update_check());
    radio = false;
    assert(!step().radio && !device_update_check());
    device_update_release_radio();
    assert(!device_update_check());
    radio = true;
    assert(step().state == UPDATE_IDLE && !checks && !downloads);
    v = device_update_snapshot();
    assert(v.development == development && v.verified && !strcmp(v.running, "1"));
    assert(device_update_snapshot().failed_trial == 3);
    uint64_t first = device_update_check();
    assert(first && device_update_snapshot().state == UPDATE_CHECKING);
    assert(!device_update_snapshot().failed_trial);
    device_update_tick(++now, false);
    device_update_leave(first); // supersedes the queued check before consumption
    assert(device_update_snapshot().draining && !device_update_check());
    assert(step().state == UPDATE_IDLE && !checks && !device_update_snapshot().draining);
    uint64_t second = device_update_check();
    assert(second && step().state == UPDATE_CHECKING);
    device_update_leave(second);
    assert(step().state == UPDATE_IDLE && step().state == UPDATE_IDLE && !fw_online_busy());

    update_identity_t old = offer();
    uint64_t again = device_update_check();
    assert(again && again != old.ticket);
    device_update_leave(again); // coalescing must also clear the prior invisible offer
    assert(!device_update_download(old) && step().state == UPDATE_IDLE);
    update_identity_t expired = offer();
    assert(device_update_download(expired));
    now += 120000; // a valid tap can expire before the worker sees it
    assert(step().state == UPDATE_EXPIRED && !downloads);

    update_identity_t id = offer(), forged = id;
    forged.digest[0] ^= 1;
    device_update_leave(old.ticket);
    assert(!device_update_download(old) && !device_update_download(forged));
    assert(device_update_download(id) && !device_update_download(id));
    device_update_leave(id.ticket); // Back cannot retract an accepted approval
    assert(!device_update_prepare_radio_off() && !device_update_check());
    assert(step().state == UPDATE_DOWNLOADING && device_update_progress() == 0);
    device_update_leave(id.ticket);
    assert(step().state == UPDATE_DOWNLOADING && !device_update_prepare_radio_off());
    assert(checks == 4 && downloads == 1 && !resets);
    corrupt = complete = true;
    v = step();
    assert(v.state == UPDATE_FAILED && v.verification_failed && !v.verifying && !selections);
    assert(v.draining && !device_update_check());
    v = step();
    assert(v.state == UPDATE_FAILED && v.verification_failed && !v.draining);
    corrupt = false;
    id = offer();
    assert(!device_update_snapshot().verification_failed && device_update_download(id));
    assert(step().state == UPDATE_DOWNLOADING);
    complete = true;
    assert(step().state == UPDATE_READY && device_update_ready() && !device_update_check());
    assert(!device_update_snapshot().verifying && device_update_progress() == 100);
    assert(device_update_version() == 2 && !strcmp(device_update_snapshot().running, "1"));

    assert(!device_update_prepare_radio_off()); // hold waits for worker acknowledgement
    step();
    assert(device_update_prepare_radio_off());
    radio = false;
    assert(device_update_choose(false) && !device_update_choose(false));
    assert(step().state == UPDATE_DEFERRED && !device_update_version() && !selections && !resets);
    assert(!device_update_check() && !device_update_choose(false));
    assert(device_update_choose(true) && device_update_block_input());
    assert(device_update_snapshot().startup == UPDATE_BOOT_RESTART && !device_update_snapshot().startup_percent);
    safe = false; // handoff wins even after the tap
    assert(step().state == UPDATE_DEFERRED && !device_update_block_input());
    assert(device_update_snapshot().startup == UPDATE_BOOT_WAIT);
    assert(device_update_choice_failed() && !selections && !device_update_choose(true));
    safe = true;
    assert(device_update_choose(true) && !device_update_choice_failed());
    step();
    assert(resets == 1 && selections == 1 && install.record.phase == FW_TRIAL);
    fclose(image);
    return 0;
}
