// Exercise the target queue bridge and retry policy without sockets or real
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
static unsigned permit, cancels, feeds;
static diagnostic_update_t last;
static void (*task)(void *);
static enum { NO_CLOCK, INTERRUPT, PEER_FIRST, EXPIRE, EMPTY, SUCCESS } mode;

static void tick(void) { fw_online_tick(&f, now, permit, false, 0); }
int64_t esp_timer_get_time(void) { return (int64_t)now * 1000; }
void vTaskDelay(TickType_t ticks) { now += ticks; tick(); }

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
        fw_online_tick(&f, now, permit, true, 0);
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
uint32_t fw_version(const fw_manifest_t *m) { (void)m; return 1; }
uint32_t fw_length(const fw_manifest_t *m) { (void)m; return 1; }
bool fw_offer(fw_install_t *i, const fw_manifest_t *m)
{
    assert(i == &f && !i->writing && m);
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

bool fw_time_ready(void) { return mode != NO_CLOCK; }
fw_tls_t fw_tls_esp(void) { return (fw_tls_t){0}; }
fw_result_t fw_http_fetch(fw_tls_t tls, fw_sink_t sink, uint32_t floor)
{
    (void)tls;
    assert(mode != NO_CLOCK && floor == 3 && sink.active(sink.ctx));
    if (mode == EMPTY) return HTTP_EMPTY;
    if (mode == EXPIRE) {
        now += 300000;
        assert(!sink.active(sink.ctx));
        return HTTP_NETWORK;
    }
    fw_manifest_t m = {0};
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

static void run(diagnostic_update_t expected)
{
    tick();
    assert(task && last == DIAG_UPDATE_CHECK);
    tick(); // must not start another task
    task(NULL);
    assert(!task);
    tick(); // consume completion
    assert(last == expected);
}

static void wait_backoff(unsigned seconds)
{
    permit = fw_online_permit(false);
    tick();
    permit = fw_online_permit(true);
    now += seconds * 1000 - 1;
    tick();
    assert(!task);
    ++now;
}

int main(void)
{
    permit = fw_online_permit(false);
    tick();
    assert(!task);
    permit = fw_online_permit(true);
    fw_online_tick(&f, now, permit, true, 0);
    assert(!task);
    mode = NO_CLOCK;
    run(DIAG_UPDATE_CLOCK);
    assert(now == 30000);
    wait_backoff(60);
    mode = INTERRUPT;
    run(DIAG_UPDATE_CANCELLED);
    assert(f.writing && cancels == 1 && !feeds);
    fw_cancel(&f); // peer finishes its own attempt
    wait_backoff(300);
    mode = PEER_FIRST;
    run(DIAG_UPDATE_BUSY);
    assert(f.writing && cancels == 2 && !feeds);
    fw_cancel(&f);
    wait_backoff(1800);
    mode = EXPIRE;
    run(DIAG_UPDATE_CANCELLED);
    wait_backoff(6 * 3600);
    mode = EMPTY;
    run(DIAG_UPDATE_EMPTY);
    wait_backoff(6 * 3600);
    mode = SUCCESS;
    run(DIAG_UPDATE_STAGED);
    assert(feeds == 1 && f.record.phase == FW_READY);
    now += 24 * 3600 * 1000;
    tick();
    assert(!task);
    return 0;
}
