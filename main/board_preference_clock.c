#include "board_preference_clock.h"
#include "preference_clock.h"
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include <sys/time.h>

// Only hand small anchors across task boundaries. Never hold this lock
// across a peripheral, flash or transport operation.
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t worker;
static pref_clock_t live;
static wifi_sync_t *owner; // LVGL only

static uint64_t elapsed(void) { return (uint64_t)esp_timer_get_time() / 1000; }

static uint32_t link_now(void *ctx)
{
    (void)ctx;
    return (uint32_t)elapsed();
}

static uint64_t read_time(void *ctx, uint64_t group, uint64_t *until)
{
    (void)ctx;
    portENTER_CRITICAL(&lock);
    pref_clock_t c = live;
    portEXIT_CRITICAL(&lock);
    if (until) *until = c.until;
    return pref_clock_read(c, group, elapsed());
}

static void peer_time(void *ctx, uint64_t group, uint64_t time, uint64_t until)
{
    (void)ctx;
    portENTER_CRITICAL(&lock);
    bool changed = pref_clock_peer(&live, group, elapsed(), time, until);
    TaskHandle_t task = worker;
    portEXIT_CRITICAL(&lock);
    if (changed && task) xTaskNotifyGive(task);
}

void board_preference_clock_service(wifi_sync_t *w)
{
    owner = w;
    w->clock.now = link_now;
    w->clock.read = read_time;
    w->clock.sample = peer_time;
}

void board_preference_clock_created(wifi_sync_t *w)
{
    board_preference_clock_service(w);
    // Only group creation establishes an origin without a fresh peer exchange.
    peer_time(NULL, w->group->saved.id, wifi_relative_origin(w->group), PREF_TIME_UTC);
}

uint64_t board_preference_time(void *unused)
{
    return read_time(unused, owner && owner->group ? owner->group->saved.id : 0, NULL);
}

void board_preference_date(const char *date)
{
    struct timeval tv;
    if (gettimeofday(&tv, NULL) || tv.tv_sec < 0) return;
    uint64_t time = (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
    if (!pref_http_date(date, time)) return;
    uint64_t until = time + PREF_HOLDOVER_MS;
    if (until > PREF_TIME_END) until = PREF_TIME_END;
    portENTER_CRITICAL(&lock);
    live = (pref_clock_t){0, time, elapsed(), until};
    TaskHandle_t task = worker;
    portEXIT_CRITICAL(&lock);
    if (task) xTaskNotifyGive(task);
}

// Disposable calibration, independent of membership and the edit log.
// Four LE uint64 fields on this board, versioned by the NVS key.
_Static_assert(sizeof(pref_clock_t) == 32, "edit clock storage");
static const char *const key = "edit_clock_v1";

static bool calibration(pref_clock_t *c, bool write)
{
    nvs_handle_t h;
    if (nvs_open("mtg_settings", write ? NVS_READWRITE : NVS_READONLY, &h) != ESP_OK) return false;
    esp_err_t err;
    if (write) {
        err = c ? nvs_set_blob(h, key, c, sizeof(*c)) : nvs_erase_key(h, key);
        if (!c && err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        if (err == ESP_OK) err = nvs_commit(h);
    } else {
        size_t size = sizeof(*c);
        err = nvs_get_blob(h, key, c, &size);
        if (size != sizeof(*c)) err = ESP_FAIL;
    }
    nvs_close(h);
    return err == ESP_OK;
}

static bool registers(i2c_master_dev_handle_t rtc, uint8_t data[11])
{
    uint8_t start = 0;
    return i2c_master_transmit_receive(rtc, &start, 1, data, 11, 10) == ESP_OK;
}

static uint64_t running_rtc(i2c_master_dev_handle_t rtc, bool calibrated)
{
    uint8_t r[11];
    if (!registers(rtc, r)) return 0;
    if (r[4] & 0x80) {
        // An oscillator stop invalidates the old mapping even if the date
        // looks reasonable. Prime a reset calendar only after a new anchor,
        // boot diagnostics and durable invalidation. Leave controls, alarm,
        // timer, offset, RAM and any valid calendar alone.
        if (!calibrated || (r[0] & 0xa2) || (r[1] & 0x80) || !calibration(NULL, true)) return 0;
        const uint8_t start[] = {4, 0, 0, 0, 1, 6, 1, 0}; // Saturday, 2000-01-01
        if (i2c_master_transmit(rtc, start, sizeof(start), 10) != ESP_OK ||
            !registers(rtc, r)) return 0;
    }
    uint64_t first = pref_rtc_ms(r);
    if (!first) return 0;
    vTaskDelay(pdMS_TO_TICKS(1200));
    if (!registers(rtc, r)) return 0;
    uint64_t second = pref_rtc_ms(r);
    return second == first + 1000 || second == first + 2000 ? second : 0;
}

static void retain(void *unused)
{
    (void)unused;
    portENTER_CRITICAL(&lock);
    worker = xTaskGetCurrentTaskHandle();
    portEXIT_CRITICAL(&lock);
    const i2c_device_config_t cfg = {.dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x51, .scl_speed_hz = CONFIG_BSP_I2C_CLK_SPEED_HZ};
    i2c_master_dev_handle_t rtc = NULL;
    bool restoring = true;
    for (;;) {
        if (!rtc && i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, &rtc) != ESP_OK) rtc = NULL;
        portENTER_CRITICAL(&lock);
        pref_clock_t c = live;
        portEXIT_CRITICAL(&lock);
        bool valid = pref_clock_read(c, c.group, elapsed()) != 0;
        uint64_t tick = rtc ? running_rtc(rtc, valid) : 0;
        uint64_t now = elapsed();
        if (restoring && tick) {
            pref_clock_t saved, restored;
            if (calibration(&saved, false) && pref_clock_restore(&restored, saved, tick, now)) {
                portENTER_CRITICAL(&lock);
                // A live UTC sample wins over an older saved calibration.
                // A just-recovered relative island may be behind its own RTC.
                if (!live.time || (live.group && (!restored.group ||
                    (live.group == restored.group &&
                     pref_clock_read(live, live.group, now) < restored.time)))) live = restored;
                c = live;
                portEXIT_CRITICAL(&lock);
            }
            restoring = false;
        }
        c.time = pref_clock_read(c, c.group, now);
        c.base = tick;
        // Refresh the RTC mapping daily while running. Neither this nor a
        // reboot extends UTC validity. Retry unavailable hardware off the UI.
        bool saved = tick && c.time && calibration(&c, true);
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(saved ? 86400000 : 60000));
    }
}

void board_preference_clock_start(void)
{
    xTaskCreate(retain, "edit_clock", 4096, NULL, 2, NULL);
}
