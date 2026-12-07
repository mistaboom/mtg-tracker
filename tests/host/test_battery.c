#include "board_battery.h"
#include "bsp/esp-bsp.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include <assert.h>
#include <setjmp.h>
#include <string.h>

static void expect(battery_icon_t actual, battery_kind_t kind, unsigned bars)
{
    assert(actual.kind == kind && actual.bars == bars);
}

static void expect_percent(int percent, bool charging)
{
    bool active = !charging;
    assert(board_battery_percent(&active) == percent && active == charging);
    assert(board_battery_percent(NULL) == percent);
}

static void policy(void)
{
    for (int p = -1; p <= 101; ++p) {
        for (int history = 0; history <= 1; ++history) {
            bool valid = p >= 0 && p <= 100;
            unsigned bars = p > 80 ? 5 : p > 60 ? 4 : p > 40 ? 3 : p > 20 ? 2 : 1;
            bool low = history;
            expect(battery_indicator(&low, BATTERY_UNPLUGGED, p),
                   !valid ? BATTERY_HIDDEN : p <= 5 ? BATTERY_CRITICAL :
                   p <= 15 || (history && p < 20) ? BATTERY_LOW : BATTERY_HIDDEN,
                   valid && p >= 6 && (p <= 15 || (history && p < 20)));
            assert(low == (valid ? p <= 15 || (history && p < 20) : history));
            expect(battery_indicator(&low, BATTERY_ACTIVE, p), valid ? BATTERY_CHARGING : BATTERY_HIDDEN,
                   valid ? bars : 0);
            expect(battery_indicator(&low, BATTERY_IDLE, p), valid ? BATTERY_PAUSED : BATTERY_HIDDEN,
                   valid && p ? bars : 0);
            expect(battery_indicator(&low, BATTERY_DONE, p), valid ? BATTERY_FULL : BATTERY_HIDDEN,
                   valid ? 5 : 0);
            expect(battery_indicator(&low, BATTERY_UNKNOWN, p), BATTERY_HIDDEN, 0);
            expect(battery_indicator(&low, BATTERY_ABSENT, p), BATTERY_HIDDEN, 0);
            assert(!low);
        }
    }
    bool low = false;
    expect(battery_indicator(&low, BATTERY_UNPLUGGED, 5), BATTERY_CRITICAL, 0);
    expect(battery_indicator(&low, BATTERY_ACTIVE, 9), BATTERY_CHARGING, 1);
    expect(battery_indicator(&low, BATTERY_UNKNOWN, 255), BATTERY_HIDDEN, 0);
    expect(battery_indicator(&low, BATTERY_UNPLUGGED, 19), BATTERY_LOW, 1);
    expect(battery_indicator(&low, BATTERY_ACTIVE, 20), BATTERY_CHARGING, 1);
    expect(battery_indicator(&low, BATTERY_UNPLUGGED, 16), BATTERY_HIDDEN, 0);
}

// Run the real worker. Supply one register image per poll. Only the read
// primitive is linked, so any attempted register write fails the build.
typedef struct {
    uint8_t status, phase, percent;
    battery_kind_t kind;
    unsigned bars;
    int fault;
    bool valid_hidden;
} poll_t;
enum { NO_BUS = 10, WRONG_ID, NO_GAUGE, NO_CHARGER, NO_DETECT, TORN_USB, TORN_PHASE,
       ZERO_MV, ADC_OFF, EXPIRE };
#define H BATTERY_HIDDEN, 0
static const poll_t polls[] = {
    {0x28,0x32,30,H,NO_BUS}, {0x28,0x32,30,H,WRONG_ID},
    {0x20,0x15,0,H}, // USB alone, even with a plausible reset percentage
    {0x28,0x30,0,H}, {0x28,0x30,0,BATTERY_CHARGING,1},
    {0x28,0x31,9,BATTERY_CHARGING,1}, {0x08,0x55,9,BATTERY_LOW,1},
    {0x08,0x55,5,BATTERY_CRITICAL,0}, {0x08,0x55,17,H,4},
    {0x08,0x55,19,BATTERY_LOW,1}, {0x00,0x15,19,H}, {0x08,0x55,19,H,0,true},
    {0x08,0x55,83,H,0,true}, // Normal play hides a healthy unplugged battery.
    {0x28,0x32,48,BATTERY_CHARGING,3}, {0x28,0x33,100,BATTERY_CHARGING,5},
    {0x28,0x14,98,BATTERY_FULL,5,EXPIRE}, {0x28,0x15,0,H},
    {0x28,0x15,0,BATTERY_PAUSED,0}, {0x28,0x15,54,BATTERY_PAUSED,3},
    {0x28,0x1d,54,BATTERY_PAUSED,3}, // VINDPM does not negate VBUS good
    {0x28,0x55,9,H}, {0x28,0x54,98,H}, {0x28,0x34,100,H}, {0x28,0x35,50,H},
    {0x28,0x12,50,H}, {0x28,0x16,50,H}, {0x28,0x17,50,H}, {0x28,0x75,50,H},
    {0x08,0x32,4,H}, {0x08,0x14,4,H}, {0x28,0x14,255,H}, {0x28,0x32,101,H},
    {0x28,0x32,55,H,NO_GAUGE}, {0x28,0x32,55,H,NO_CHARGER},
    {0x28,0x15,55,H,NO_DETECT}, {0x28,0x32,55,H,TORN_USB},
    {0x28,0x32,55,H,TORN_PHASE}, {0x28,0x32,55,H,ZERO_MV},
    {0x08,0x55,7,BATTERY_LOW,1,ADC_OFF}, // gauge independent of voltage channel
    {0x28,0x32,55,BATTERY_CHARGING,3},
    {0x28,0x32,55,H,1}, {0x28,0x32,55,H,2}, {0x28,0x32,55,H,3},
    {0x28,0x32,55,H,4}, {0x28,0x32,55,H,5}, {0x28,0x32,55,H,6},
    {0x28,0x32,55,H,7}, {0x28,0x32,55,H,8},
    {0x28,0x32,55,BATTERY_CHARGING,3},
};
static unsigned index_now, status_reads, reads, attachments;
static int64_t ms;
static jmp_buf finished;
static void (*worker)(void *);
static uint8_t pmic[256];

int64_t esp_timer_get_time(void) { return ms * 1000; }
int xTaskCreate(void (*task)(void *), const char *name, unsigned stack, void *arg,
                unsigned priority, TaskHandle_t *handle)
{
    (void)name; (void)stack; (void)priority; (void)handle;
    assert(!arg && !worker);
    worker = task;
    return pdPASS;
}

i2c_master_bus_handle_t bsp_i2c_get_handle(void)
{
    return polls[index_now].fault == NO_BUS ? NULL : pmic;
}

// Only the explicit shutdown path writes to the PMIC. The battery monitor
// must retain its read-only handle across polling cycles.
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t device, const uint8_t *data, size_t size, int timeout)
{
    (void)device; (void)data; (void)size; (void)timeout;
    assert(false);
    return ESP_FAIL;
}

esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t device)
{
    (void)device;
    assert(false);
    return ESP_FAIL;
}

esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus, const i2c_device_config_t *config,
                                   i2c_master_dev_handle_t *device)
{
    assert(bus == pmic && config->device_address == 0x34 && !attachments);
    ++attachments;
    assert(config->scl_speed_hz == CONFIG_BSP_I2C_CLK_SPEED_HZ);
    *device = pmic;
    return ESP_OK;
}

esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t device, const uint8_t *reg, size_t length,
                                      uint8_t *out, size_t size, int timeout)
{
    assert(device == pmic && length == 1 && timeout > 0 && timeout <= 10);
    assert((*reg == 0 || *reg == 0x34) ? size == 2 : *reg == 0x61 ? size == 4 :
           size == 1 && (*reg == 3 || *reg == 0x18 || *reg == 0x68 || *reg == 0x30 ||
                          *reg == 0xa4 || *reg == 0x50));
    poll_t p = polls[index_now];
    pmic[3] = p.fault == WRONG_ID ? 0x42 : 0x4a;
    pmic[0] = p.status;
    pmic[1] = p.phase;
    pmic[0x18] = p.fault == NO_GAUGE ? 2 : p.fault == NO_CHARGER ? 8 : 10;
    pmic[0x68] = p.fault != NO_DETECT;
    pmic[0x30] = p.fault != ADC_OFF;
    pmic[0x34] = p.fault == ZERO_MV ? 0xc0 : 0xce; // mask debug bits
    pmic[0x35] = p.fault == ZERO_MV ? 0 : 0x74;
    pmic[0xa4] = p.percent;
    memcpy(out, pmic + *reg, size);
    if (!*reg && status_reads++) {
        if (p.fault == TORN_USB) out[0] ^= 0x20;
        if (p.fault == TORN_PHASE) out[1] ^= 1;
    }
    // A failed transaction can still have populated the destination.
    return ++reads == (unsigned)p.fault ? ESP_ERR_TIMEOUT : ESP_OK;
}

void vTaskDelay(TickType_t ticks)
{
    assert(ticks == pdMS_TO_TICKS(2000));
    poll_t p = polls[index_now];
    expect(board_battery_icon(), p.kind, p.bars);
    expect_percent(p.kind != BATTERY_HIDDEN || p.valid_hidden ? p.percent : -1,
                   p.kind == BATTERY_CHARGING);
    if (p.fault == EXPIRE) {
        ms += 5999;
        expect(board_battery_icon(), p.kind, p.bars);
        expect_percent(p.percent, p.kind == BATTERY_CHARGING);
        ++ms;
        expect(board_battery_icon(), BATTERY_HIDDEN, 0);
        expect_percent(-1, false);
    }
    ms += ticks;
    reads = status_reads = 0;
    if (++index_now == sizeof(polls) / sizeof(*polls)) longjmp(finished, 1);
}

int main(void)
{
    policy();
    expect(board_battery_icon(), BATTERY_HIDDEN, 0);
    expect_percent(-1, false);
    board_battery_start();
    assert(worker);
    if (!setjmp(finished)) worker(NULL);
    assert(attachments == 1);
}
