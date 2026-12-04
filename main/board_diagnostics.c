#include "board_diagnostics.h"
#include "board_journal.h"
#include "board_power_log.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <string.h>

// Little-endian ESP32-S3 payload. The journal supplies sequence and checksum.
typedef struct {
    uint8_t version, kind, page, detail;
    uint32_t uptime_ms, idle_ms, free_bytes, minimum_bytes, largest_block;
    uint16_t stack_free, dropped;
    uint8_t data[24];
} diagnostic_t;
_Static_assert(sizeof(diagnostic_t) == 52, "Keep the diagnostic decoder in sync");

static QueueHandle_t pending;
static atomic_uint dropped;
static atomic_uint page;
static atomic_uint last_input;
static diagnostic_page_t play_view = DIAG_PLAY;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void write_events(void *unused)
{
    (void)unused;
    bool ready = false;
    diagnostic_t record;
    for (;;) {
        if (!ready) {
            ready = board_journal_open();
            if (!ready) {
                ESP_LOGW("diagnostics", "Journal unavailable, retrying in one minute");
                vTaskDelay(pdMS_TO_TICKS(60000));
                continue;
            }
        }
        if (xQueueReceive(pending, &record, portMAX_DELAY) != pdTRUE) continue;
        // Heap walks, flash programming and sector rotation stay out of input callbacks.
        multi_heap_info_t info;
        heap_caps_get_info(&info, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        record.free_bytes = info.total_free_bytes;
        record.minimum_bytes = info.minimum_free_bytes;
        record.largest_block = info.largest_free_block;
        if (!board_journal_append((const uint8_t *)&record)) {
            atomic_fetch_add(&dropped, 1);
            ready = false;
            ESP_LOGW("diagnostics", "Journal write failed");
            vTaskDelay(pdMS_TO_TICKS(10000));
        }
    }
}

static void submit(diagnostic_t *record)
{
    if (!pending) return;
    uint32_t now = now_ms();
    record->version = 1;
    record->uptime_ms = now;
    record->idle_ms = now - atomic_load(&last_input);
    record->page = atomic_load(&page);
    if (record->kind == DIAG_DOWN || record->kind == DIAG_UP || record->kind == DIAG_SIDE)
        atomic_store(&last_input, now);
    unsigned lost = atomic_load(&dropped);
    record->dropped = lost > UINT16_MAX ? UINT16_MAX : lost;
    unsigned stack = uxTaskGetStackHighWaterMark(NULL);
    record->stack_free = stack > UINT16_MAX ? UINT16_MAX : stack;
    if (xQueueSend(pending, record, 0) != pdTRUE) atomic_fetch_add(&dropped, 1);
}

void board_diagnostics_start(unsigned reason)
{
    pending = xQueueCreate(24, sizeof(diagnostic_t));
    if (!pending || xTaskCreate(write_events, "diagnostics", 4096, NULL, 1, NULL) != pdPASS) {
        if (pending) vQueueDelete(pending);
        pending = NULL;
        ESP_LOGW("diagnostics", "Recorder allocation failed");
        return;
    }
    diagnostic_t boot = {.kind = DIAG_BOOT, .detail = reason};
    boot.data[0] = esp_rom_get_reset_reason(0);
    memcpy(boot.data + 1, esp_app_get_description()->app_elf_sha256, 8);
    submit(&boot);
}

void board_diagnostics_power(void)
{
    diagnostic_t power = {.kind = DIAG_POWER};
    board_power_log(power.data);
    submit(&power);
}

// The tracker and all its editors share one LVGL screen. Remember which editor
// to report when returning from Settings, Dice or a canceled Reset dialog.
void board_diagnostics_page(diagnostic_page_t next)
{
    if (next == DIAG_PLAY || (next >= DIAG_BASE && next <= DIAG_MARKER &&
                              atomic_load(&page) != DIAG_TRANSFERS)) play_view = next;
    if (atomic_exchange(&page, next) == (unsigned)next) return;
    board_diagnostics_event(DIAG_PAGE, 0);
}

void board_diagnostics_resume_play(void)
{
    board_diagnostics_page(play_view);
}

void board_diagnostics_event(diagnostic_event_t event, uint32_t value)
{
    if (event == DIAG_TOUCH_ERROR) {
        // A stuck bus can issue the same error indefinitely. Bound flash wear.
        static bool seen;
        static uint32_t previous;
        uint32_t now = now_ms();
        if (seen && now - previous < 60000) return;
        seen = true;
        previous = now;
    }
    diagnostic_t record = {.kind = event};
    if (event == DIAG_SIDE) record.detail = value;
    memcpy(record.data, &value, sizeof(value));
    submit(&record);
}

void board_diagnostics_fw(diagnostic_source_t source, diagnostic_update_t status)
{
    static const char *const sources[] = {"unknown", "https", "peer", "usb-or-recovered-seal"};
    static const char *const states[] = {
        "unknown", "check", "empty", "current", "clock", "network", "protocol",
        "rejected", "busy", "cancelled", "start", "staged"
    };
    if ((unsigned)source >= sizeof sources / sizeof *sources ||
        (unsigned)status >= sizeof states / sizeof *states) return;
    ESP_LOGI("firmware", "source=%s status=%s", sources[source], states[status]);
    diagnostic_t record = {.kind = DIAG_FW_SOURCE, .detail = source, .data = {status}};
    submit(&record);
}

void board_diagnostics_tick(void)
{
    static uint32_t previous;
    uint32_t now = now_ms();
    if (now - previous < 60000) return;
    previous = now;
    board_diagnostics_event(DIAG_HEARTBEAT, 0);
}
