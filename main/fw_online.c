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
// Job inputs are immutable from task creation until completion. The
// completion queue publishes found from the network task to the owner.
static bool downloading;
static fw_manifest_t approval, found;
static atomic_bool cancelled;
static int64_t started;
static fw_download_t download;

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
    int64_t limit = downloading ? 300000000LL : 60000000LL;
    return !atomic_load(&cancelled) && ticket == atomic_load(&generation) &&
           esp_timer_get_time() - started < limit;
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
    bool ready = false;
    if (active(NULL) && fw_time_begin()) {
        while (active(NULL) && esp_timer_get_time() - started < 30000000LL) {
            if (fw_time_ready()) {
                ready = true;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(500));
        }
    }
    fw_time_end(); // No recurring DNS or SNTP work after a manual operation.
    if (ready && active(NULL)) {
        fw_sink_t sink = {.active = active, .submit = deliver};
        result = fw_http_fetch(fw_tls_esp(), sink, downloading ? &approval : NULL, &found);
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

bool fw_online_busy(void) { return ticket != 0; }

bool fw_online_start(unsigned permit, const fw_manifest_t *approved)
{
    if (ticket || !permit || permit != atomic_load(&generation)) return false;
    if (!requests) requests = xQueueCreate(1, sizeof(message_t));
    if (!replies) replies = xQueueCreate(1, sizeof(fw_result_t));
    downloading = approved != NULL;
    if (downloading) approval = *approved;
    started = esp_timer_get_time();
    atomic_store(&cancelled, false);
    ticket = permit;
    if (!requests || !replies ||
        xTaskCreate(network, "fw_https", 12288, NULL, 1, NULL) != pdPASS) {
        ticket = 0;
        board_diagnostics_fw(DIAG_SRC_HTTPS, DIAG_UPDATE_NETWORK);
        return false;
    }
    if (!downloading) board_diagnostics_fw(DIAG_SRC_HTTPS, DIAG_UPDATE_CHECK);
    return true;
}

bool fw_online_tick(fw_install_t *f, unsigned permit, bool playing,
                    fw_result_t *result, fw_manifest_t *manifest)
{
    if (!ticket) return false;
    // Cancellation sticks even if the caller restores the same permit while
    // a TLS read drains. Only this transport's writer may be released.
    if (permit != ticket) atomic_store(&cancelled, true);
    if (!active(NULL)) fw_download_end(&download, f);
    else if (playing && downloading) return false; // bounded backpressure between flash batches

    message_t msg;
    if (xQueueReceive(requests, &msg, 0) != pdTRUE) return false;
    if (msg.done) {
        fw_download_end(&download, f);
        *result = msg.result == HTTP_STAGED || active(NULL) ? msg.result : HTTP_CANCELLED;
        if (*result == HTTP_FOUND) *manifest = found;
        else if (*result != HTTP_STAGED) board_diagnostics_fw(DIAG_SRC_HTTPS, status(*result));
        ticket = 0;
        return true;
    }
    const fw_manifest_t *approved = downloading && active(NULL) ? &approval : NULL;
    fw_result_t reply = fw_download_accept(&download, f, approved, &msg.delivery);
    if (msg.delivery.manifest && reply == HTTP_OK_MORE)
        board_diagnostics_fw(DIAG_SRC_HTTPS, DIAG_UPDATE_START);
    if (reply == HTTP_STAGED) board_diagnostics_fw(DIAG_SRC_HTTPS, DIAG_UPDATE_STAGED);
    xQueueSend(replies, &reply, 0);
    return false;
}
