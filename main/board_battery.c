#include "board_battery.h"
#include "board_power_bus.h"
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum {
    POLL_MS = 2000, STALE_MS = 3 * POLL_MS,
    USB_GOOD = 0x20, CELL_PRESENT = 0x08, GAUGE_ON = 0x08, CHARGER_ON = 0x02,
    DIRECTION_MASK = 0x60, PHASE_MASK = 0x07,
    STANDBY = 0, CHARGE = 1, DISCHARGE = 2, DONE = 4, NOT_CHARGING = 5,
};

typedef struct {
    uint8_t status[2], enable, detect, adc, percent;
    uint16_t mv;
} reading_t;

typedef struct {
    battery_icon_t icon;
    int percent;
} battery_snapshot_t;

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static battery_snapshot_t latest = {.percent = -1};
static int64_t sampled_ms;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static battery_snapshot_t snapshot(void)
{
    portENTER_CRITICAL(&lock);
    battery_snapshot_t value = latest;
    int64_t at = sampled_ms;
    portEXIT_CRITICAL(&lock);
    if (now_ms() - at >= STALE_MS) return (battery_snapshot_t){.percent = -1};
    return value;
}

battery_icon_t board_battery_icon(void)
{
    return snapshot().icon;
}

int board_battery_percent(bool *charging)
{
    battery_snapshot_t value = snapshot();
    if (charging) *charging = value.icon.kind == BATTERY_CHARGING;
    return value.percent;
}

// Bracket telemetry with live status. Discard a torn hot-plug or phase
// transition. Never consume IRQ latches, change charge settings or reset the gauge.
static bool sample(i2c_master_dev_handle_t pmic, reading_t *r)
{
    uint8_t id, voltage[2], end[2];
    if (!power_read(pmic, 0x03, &id, 1) || id != AXP2101_ID ||
        !power_read(pmic, 0x00, r->status, 2) ||
        !power_read(pmic, 0x18, &r->enable, 1) ||
        !power_read(pmic, 0x68, &r->detect, 1) ||
        !power_read(pmic, 0x30, &r->adc, 1) ||
        !power_read(pmic, 0x34, voltage, 2) ||
        !power_read(pmic, 0xa4, &r->percent, 1) ||
        !power_read(pmic, 0x00, end, 2)) return false;
    r->mv = ((voltage[0] & 0x3f) << 8) | voltage[1];
    return !((end[0] ^ r->status[0]) & (USB_GOOD | CELL_PRESENT)) &&
           !((end[1] ^ r->status[1]) & (DIRECTION_MASK | PHASE_MASK));
}

static int voltage_mv(const reading_t *r)
{
    return (r->adc & 1) && r->mv && r->mv != 0x3fff ? (int)r->mv : -1;
}

static battery_source_t classify(const reading_t *r)
{
    // With detection disabled the PMIC can assert presence even without a cell.
    if (!(r->detect & 1)) return BATTERY_UNKNOWN;
    if (!(r->status[0] & CELL_PRESENT)) return BATTERY_ABSENT;
    if (!(r->enable & GAUGE_ON) || r->percent > 100) return BATTERY_UNKNOWN;
    if ((r->adc & 1) && voltage_mv(r) < 0) return BATTERY_UNKNOWN;

    unsigned direction = (r->status[1] & DIRECTION_MASK) >> 5;
    unsigned phase = r->status[1] & PHASE_MASK;
    if (!(r->status[0] & USB_GOOD)) {
        if (phase == NOT_CHARGING && (direction == DISCHARGE || direction == STANDBY))
            return BATTERY_UNPLUGGED;
        return BATTERY_UNKNOWN;
    }
    if (!(r->enable & CHARGER_ON)) return BATTERY_UNKNOWN;
    if (direction == CHARGE && phase < DONE) return BATTERY_ACTIVE;
    if (direction == STANDBY && phase == DONE) return BATTERY_DONE;
    // The live phase explicitly says not charging. Standby excludes a cell
    // supplementing a weak supply. This says nothing about cause or duration.
    if (direction == STANDBY && phase == NOT_CHARGING) return BATTERY_IDLE;
    return BATTERY_UNKNOWN;
}

static bool log_limits(i2c_master_dev_handle_t pmic)
{
    uint8_t limits[4], ts;
    if (!power_read(pmic, 0x61, limits, sizeof(limits)) || !power_read(pmic, 0x50, &ts, 1))
        return false;
    ESP_LOGI("battery", "AXP2101 settings 61..64=%02x/%02x/%02x/%02x TS50=%02x",
             limits[0], limits[1], limits[2], limits[3], ts);
    return true;
}

static void monitor(void *unused)
{
    (void)unused;
    i2c_master_dev_handle_t pmic = NULL;
    bool low = false, logged_limits = false;
    int64_t last_valid_ms = -STALE_MS;
    int last_status = -1, last_percent = -1;
    for (;;) {
        if (!pmic) pmic = power_attach(bsp_i2c_get_handle(), AXP2101_ADDRESS);
        reading_t r = {0};
        bool ok = pmic && sample(pmic, &r);
        battery_source_t source = ok ? classify(&r) : BATTERY_UNKNOWN;
        // A4 resets to zero and has no ready flag. After insertion/startup
        // or a gap, require another good poll before displaying a zero.
        bool valid = source != BATTERY_UNKNOWN && source != BATTERY_ABSENT;
        int64_t at = now_ms();
        if (valid && !r.percent && at - last_valid_ms >= STALE_MS) source = BATTERY_UNKNOWN;
        last_valid_ms = valid ? at : -STALE_MS;
        battery_icon_t icon = battery_indicator(&low, source, r.percent);
        int percent = valid && source != BATTERY_UNKNOWN ? r.percent : -1;
        portENTER_CRITICAL(&lock);
        latest = (battery_snapshot_t){.icon = icon, .percent = percent};
        sampled_ms = at;
        portEXIT_CRITICAL(&lock);

        if (ok && !logged_limits) logged_limits = log_limits(pmic);
        // Ignore fluctuating current-limit and thermal flags for log throttling.
        int status = ok ? ((r.status[0] & (USB_GOOD | CELL_PRESENT)) << 8) |
                          (r.status[1] & (DIRECTION_MASK | PHASE_MASK)) : -2;
        if (status != last_status || percent != last_percent) {
            if (ok) {
                bool cell = (r.detect & 1) && (r.status[0] & CELL_PRESENT);
                ESP_LOGI("battery", "status=%02x/%02x usb_good=%d cell=%d enable18=%02x detect68=%02x "
                         "adc30=%02x percent=%d mV=%d icon=%d (-1 unavailable)",
                         r.status[0], r.status[1], !!(r.status[0] & USB_GOOD),
                         (r.detect & 1) ? (int)cell : -1, r.enable, r.detect, r.adc, percent,
                         cell ? voltage_mv(&r) : -1, (int)icon.kind);
            } else ESP_LOGW("battery", "No consistent PMIC reading, retrying");
            last_status = status;
            last_percent = percent;
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

void board_battery_start(void)
{
    if (xTaskCreate(monitor, "battery", 4096, NULL, 2, NULL) != pdPASS)
        ESP_LOGW("battery", "Monitor unavailable");
}
