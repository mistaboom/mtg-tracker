#include "fw_online.h"
#include "fw_tls_esp.h"
#include "board_diagnostics.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <stdatomic.h>

// One outstanding request. The network task keeps its buffers alive until
// the installer owner replies. Neither queue is ever waited on by LVGL.
typedef struct {
    fw_delivery_t delivery;
    bool done;
    fw_result_t result;
} message_t;
static QueueHandle_t requests, replies;
static atomic_uint generation = 1;
static unsigned ticket;
static uint32_t floor_version;
static int64_t started;
static fw_download_t download;
static fw_schedule_t schedule;

unsigned fw_online_permit(bool allowed)
{
    static bool granted; // UI task only
    if (allowed) {
        granted = true;
        return atomic_load(&generation);
    }
    // Invalidate once per interruption. Zero is reserved for "no permit".
    if (!granted) return 0;
    granted = false;
    unsigned next = atomic_load(&generation) + 1;
    atomic_store(&generation, next ? next : 1);
    return 0;
}

static bool active(void *ctx)
{
    return ticket == atomic_load(&generation) && esp_timer_get_time() - started < 300000000LL;
}

static fw_result_t deliver(void *ctx, const fw_delivery_t *delivery)
{
    message_t msg = {.delivery = *delivery};
    fw_result_t reply;
    xQueueSend(requests, &msg, portMAX_DELAY);
    xQueueReceive(replies, &reply, portMAX_DELAY);
    return reply;
}

static void network(void *unused)
{
    fw_result_t result = HTTP_CLOCK;
    while (active(NULL) && esp_timer_get_time() - started < 30000000LL) {
        if (fw_time_ready()) {
            fw_sink_t sink = {.active = active, .submit = deliver};
            result = fw_http_fetch(fw_tls_esp(), sink, floor_version);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    if (result != HTTP_STAGED && !active(NULL)) result = HTTP_CANCELLED;
    ESP_LOGI("firmware", "source=https stack-free-min=%u",
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
    message_t done = {.done = true, .result = result};
    xQueueSend(requests, &done, portMAX_DELAY);
    // The owner can reuse the job as soon as it receives done.
    vTaskDelete(NULL);
}

static diagnostic_update_t status(fw_result_t result)
{
    switch (result) {
    case HTTP_EMPTY: return DIAG_UPDATE_EMPTY;
    case HTTP_CURRENT: return DIAG_UPDATE_CURRENT;
    case HTTP_CLOCK: return DIAG_UPDATE_CLOCK;
    case HTTP_NETWORK: return DIAG_UPDATE_NETWORK;
    case HTTP_REJECTED: return DIAG_UPDATE_REJECTED;
    case HTTP_BUSY: return DIAG_UPDATE_BUSY;
    case HTTP_CANCELLED: return DIAG_UPDATE_CANCELLED;
    case HTTP_STAGED: return DIAG_UPDATE_STAGED;
    default: return DIAG_UPDATE_PROTOCOL;
    }
}

void fw_online_tick(fw_install_t *f, uint32_t now, unsigned permit, bool playing, uint32_t jitter)
{
    bool allowed = permit && permit == atomic_load(&generation);
    if (!ticket) {
        if (playing || !fw_check_due(&schedule, now, f, allowed)) return;
        if (!requests) requests = xQueueCreate(1, sizeof(message_t));
        if (!replies) replies = xQueueCreate(1, sizeof(fw_result_t));
        ticket = permit;
        floor_version = fw_download_floor(f);
        started = esp_timer_get_time();
        if (!requests || !replies ||
            xTaskCreate(network, "fw_https", 12288, NULL, 1, NULL) != pdPASS) {
            ticket = 0;
            board_diagnostics_fw(DIAG_SRC_HTTPS, DIAG_UPDATE_NETWORK);
            fw_checked(&schedule, now, HTTP_NETWORK, jitter);
        } else board_diagnostics_fw(DIAG_SRC_HTTPS, DIAG_UPDATE_CHECK);
        return;
    }

    // Release an interrupted writer promptly, even inside DNS or a TLS read.
    // A stale delivery cannot reclaim it or cancel a subsequent peer writer.
    allowed = allowed && permit == ticket && active(NULL);
    if (!allowed) fw_download_end(&download, f);
    else if (playing) return; // leave the single batch queued, applying backpressure
    message_t msg;
    if (xQueueReceive(requests, &msg, 0) != pdTRUE) return;
    if (msg.done) {
        fw_download_end(&download, f);
        if (msg.result != HTTP_STAGED) board_diagnostics_fw(DIAG_SRC_HTTPS, status(msg.result));
        fw_checked(&schedule, now, msg.result, jitter);
        ticket = 0;
        return;
    }
    fw_result_t result = fw_download_accept(&download, f, allowed && active(NULL), &msg.delivery);
    if (msg.delivery.manifest && result == HTTP_OK_MORE)
        board_diagnostics_fw(DIAG_SRC_HTTPS, DIAG_UPDATE_START);
    if (result == HTTP_STAGED) board_diagnostics_fw(DIAG_SRC_HTTPS, DIAG_UPDATE_STAGED);
    xQueueSend(replies, &result, 0);
}
