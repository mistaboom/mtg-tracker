// Exercise the target manual queue bridge without sockets or real
// threads. Run the owner when the network task would block awaiting a reply.
#include "fw_online.h"
#include "fw_tls_esp.h"
#include "board_diagnostics.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <assert.h>
#include <string.h>

static fw_install_t f = {.healthy = true, .record = {.accepted = 2, .failed = 3}};
static uint32_t now;
static unsigned permit, cancels, feeds, starts, requests, begins;
static diagnostic_update_t last;
static void (*task)(void *);
static bool polling;
static unsigned clock_jobs;
static enum { CLOCK_ERROR, CLOCK_CANCEL, NO_CLOCK, INTERRUPT, PEER_FIRST, EXPIRE, EMPTY, DISCOVER, DISCARD, SUCCESS } mode;

static fw_result_t result;
static fw_manifest_t found;
static const fw_manifest_t image = {{1}};
static bool tick(void) { return fw_online_tick(&f, permit, false, &result, &found); }
int64_t esp_timer_get_time(void) { return (int64_t)now * 1000; }
void vTaskDelay(TickType_t ticks)
{
    assert(polling);
    now += ticks;
    if (mode == CLOCK_CANCEL) {
        fw_online_permit(false);
        permit = fw_online_permit(true);
    }
    tick();
}

struct test_queue { size_t size; bool full; uint8_t data[128]; };
QueueHandle_t xQueueCreate(unsigned depth, size_t size)
{
    static struct test_queue q[2];
    static unsigned count;
    assert(depth == 1 && count < 2 && size <= sizeof q[0].data);
    q[count].size = size;
    return &q[count++];
}

int xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    (void)wait;
    assert(!q->full);
    memcpy(q->data, item, q->size);
    q->full = true;
    return pdTRUE;
}

int xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    if (!q->full && wait == portMAX_DELAY) {
        assert(!fw_online_tick(&f, permit, true, &result, &found));
        if (mode != INTERRUPT || !f.writing || !cancels) assert(!q->full);
        if (!q->full) tick();
        assert(q->full);
    }
    if (!q->full) return 0;
    memcpy(item, q->data, q->size);
    q->full = false;
    return pdTRUE;
}

int xTaskCreate(void (*fn)(void *), const char *name, unsigned stack, void *arg,
                unsigned priority, TaskHandle_t *handle)
{
    (void)name; (void)stack; (void)priority; (void)handle;
    assert(!arg && !task);
    ++starts;
    task = fn;
    return pdPASS;
}

void vTaskDelete(TaskHandle_t handle) { assert(!handle && task); task = NULL; }
void board_diagnostics_fw(diagnostic_source_t src, diagnostic_update_t status)
{
    assert(src == DIAG_SRC_HTTPS);
    last = status;
}

// The signed fixture tests exercise the full installer. Here every image is
// one byte, and a second writer or an unowned cancel must fail immediately.
bool fw_same_image(const fw_manifest_t *a, const fw_manifest_t *b)
{
    return !memcmp(a, b, FW_SIGNED);
}
uint32_t fw_length(const fw_manifest_t *m) { (void)m; return 1; }
bool fw_offer(fw_install_t *i, const fw_manifest_t *m)
{
    assert(i == &f && !i->writing && m);
    ++begins;
    return i->writing = true;
}
bool fw_feed(fw_install_t *i, uint32_t off, const uint8_t *p, size_t n)
{
    assert(i == &f && i->writing && off == 0 && n == 1 && *p == 42);
    ++feeds;
    i->writing = false;
    i->record.phase = FW_READY;
    return true;
}
void fw_cancel(fw_install_t *i)
{
    assert(i == &f && i->writing);
    ++cancels;
    i->writing = false;
}

bool fw_time_begin(void)
{
    assert(!polling);
    ++clock_jobs;
    polling = mode != CLOCK_ERROR;
    return polling;
}
bool fw_time_ready(void) { return mode != NO_CLOCK && mode != CLOCK_CANCEL; }
void fw_time_end(void) { polling = false; }
fw_tls_t fw_tls_esp(void) { return (fw_tls_t){0}; }
fw_result_t fw_http_fetch(fw_tls_t tls, fw_sink_t sink,
                          const fw_manifest_t *approved, fw_manifest_t *out)
{
    (void)tls;
    ++requests;
    assert(!polling && mode != NO_CLOCK && sink.active(sink.ctx));
    if (mode == DISCOVER || mode == DISCARD) {
        assert(!approved && out);
        *out = image;
        return HTTP_FOUND;
    }
    if (mode == EMPTY) return HTTP_EMPTY;
    if (mode == EXPIRE) {
        now += 300000;
        assert(!sink.active(sink.ctx));
        return HTTP_NETWORK;
    }
    assert(approved && fw_same_image(approved, &image));
    fw_manifest_t m = image;
    fw_delivery_t offer = {.manifest = &m};
    if (mode == PEER_FIRST) {
        assert(fw_offer(&f, &m));
        return sink.submit(sink.ctx, &offer);
    }
    assert(sink.submit(sink.ctx, &offer) == HTTP_OK_MORE);
    assert(last == DIAG_UPDATE_START && f.writing);
    if (mode == INTERRUPT) {
        // Wi-Fi loss or a handoff revoked permission between owner ticks.
        // Only the most recent UI tick survived the overwrite queue.
        assert(!fw_online_permit(false));
        permit = fw_online_permit(true);
        assert(!sink.active(sink.ctx));
        tick();
        assert(!f.writing && cancels == 1);
        assert(fw_offer(&f, &m)); // peer takes over before the stale reply
    }
    uint8_t byte = 42;
    return sink.submit(sink.ctx, &(fw_delivery_t){.bytes = &byte, .len = 1});
}

static void idle(void)
{
    unsigned before = starts, sent = requests, writes = begins, clocks = clock_jobs;
    for (unsigned hour = 0; hour < 48; ++hour) {
        permit = fw_online_permit(false);
        assert(!tick());
        now += 3600000;
        permit = fw_online_permit(true);
        assert(!tick() && !task && !fw_online_busy());
    }
    assert(starts == before && requests == sent && begins == writes && clock_jobs == clocks && !polling);
}

static void run(bool approve, fw_result_t expected)
{
    fw_manifest_t offer = image;
    assert(fw_online_start(permit, approve ? &offer : NULL));
    offer.bytes[0] ^= 1; // the worker must hold its own copy
    assert(task && fw_online_busy() && !fw_online_start(permit, &image));
    assert(!tick());
    task(NULL);
    assert(!task && fw_online_busy());
    if (mode == DISCARD) {
        // A completed response is already queued when Back arrives.
        assert(fw_online_tick(&f, 0, false, &result, &found));
    } else assert(tick());
    assert(result == expected && !fw_online_busy() && !tick());
    idle(); // no scheduled retries, including after terminal failures
}

int main(void)
{
    permit = fw_online_permit(false);
    assert(!fw_online_start(permit, NULL));
    idle();
    assert(!starts && !requests && !begins);
    mode = CLOCK_ERROR;
    run(false, HTTP_CLOCK);
    mode = CLOCK_CANCEL;
    run(false, HTTP_CANCELLED);
    assert(clock_jobs == 2 && !requests);
    uint32_t before = now;
    mode = NO_CLOCK;
    run(false, HTTP_CLOCK);
    assert(now - before == 30000 + 48 * 3600000 && !requests);
    mode = EMPTY;
    run(false, HTTP_EMPTY);
    mode = EXPIRE;
    run(false, HTTP_CANCELLED);
    mode = DISCARD;
    run(false, HTTP_CANCELLED);
    assert(!found.bytes[0]); // stale completion did not escape
    mode = DISCOVER;
    run(false, HTTP_FOUND);
    assert(fw_same_image(&found, &image) && !begins && !feeds);
    mode = INTERRUPT;
    run(true, HTTP_CANCELLED);
    assert(f.writing && cancels == 1 && !feeds);
    fw_cancel(&f); // peer finishes its own attempt
    mode = PEER_FIRST;
    run(true, HTTP_BUSY);
    assert(f.writing && cancels == 2 && !feeds);
    fw_cancel(&f);
    mode = SUCCESS;
    run(true, HTTP_STAGED);
    assert(last == DIAG_UPDATE_STAGED && feeds == 1 && f.record.phase == FW_READY);
    return 0;
}
