// Run the worker and the vendor's QMI8658 driver with a simulated I2C bus
// and clock. The fake scheduler can switch screens during waits and transfers.
#include "board_motion.h"
#include "bsp/esp-bsp.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "qmi8658.h"
#include <assert.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

enum { LEAVE_DICE_MS = 8000 };
typedef enum {
    SINGLE_LOSS, OUTAGE, DISCONNECTED, LEAVE_DURING_WARMUP, LEAVE_DURING_READ, BOOT_OFF, STOP_FAULT
} scenario_t;
static scenario_t scenario;
static jmp_buf parked;
static void (*run_worker)(void *);
static uint32_t now, notices, left_at;
static unsigned attachments, releases, faults, published, recovered, deadlines;
static bool attached, awake, on_tray;
static uint8_t registers[128];

int64_t esp_timer_get_time(void) { return (int64_t)now * 1000; }
TickType_t xTaskGetTickCount(void) { return now; }
int xTaskCreate(void (*task)(void *), const char *name, unsigned stack, void *arg,
                unsigned priority, TaskHandle_t *handle)
{
    (void)name; (void)stack; (void)arg; (void)priority;
    run_worker = task;
    *handle = &run_worker;
    return pdPASS;
}
void xTaskNotifyGive(TaskHandle_t handle) { assert(handle == &run_worker); ++notices; }
i2c_master_bus_handle_t bsp_i2c_get_handle(void) { return registers; }

static void leave_tray(void)
{
    on_tray = false;
    board_motion_request(true, false);
    left_at = now;
}

uint32_t ulTaskNotifyTake(int clear, TickType_t wait)
{
    assert(clear == pdTRUE);
    if (notices) { uint32_t n = notices; notices = 0; return n; }
    if (wait == portMAX_DELAY) {
        assert(!awake);
        ++deadlines;
        longjmp(parked, 1);
    }
    board_motion_sample_t sample;
    while (board_motion_read(&sample)) {
        assert(on_tray && sample.time_ms <= now);
        assert(sample.x_g == 1.0f && sample.y_g == 2.0f && sample.z_g == -0.5f);
        assert(fabsf(sample.gyro_x_rad_s + M_PI) < 0.00001f);
        assert(fabsf(sample.gyro_y_rad_s + M_PI / 2) < 0.00001f);
        assert(fabsf(sample.gyro_z_rad_s + M_PI / 4) < 0.00001f);
        ++published;
        if (faults) ++recovered;
    }
    if (on_tray && scenario == LEAVE_DURING_WARMUP && now < 35 && now + wait >= 35) {
        now = 35;
        leave_tray();
        return 1;
    }
    if (on_tray && now + wait >= LEAVE_DICE_MS) {
        now = LEAVE_DICE_MS;
        leave_tray();
        return 1;
    }
    now += wait;
    return 0;
}

static bool may_configure(void)
{
    return on_tray || scenario == BOOT_OFF || scenario == STOP_FAULT;
}

esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus, const i2c_device_config_t *config,
                                    i2c_master_dev_handle_t *handle)
{
    assert(bus == registers && config->device_address == QMI8658_ADDRESS_HIGH && !attached && may_configure());
    attached = true;
    *handle = registers;
    ++attachments;
    return ESP_OK;
}

esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t handle)
{
    assert(attached && handle == registers && (!awake || scenario == STOP_FAULT));
    attached = false;
    ++releases;
    return ESP_OK;
}

esp_err_t i2c_master_transmit(i2c_master_dev_handle_t handle, const uint8_t *data, size_t size, int timeout_ms)
{
    assert(attached && handle == registers && size == 2 && timeout_ms > 0);
    if (scenario == STOP_FAULT && !on_tray && faults < 4) {
        assert(data[0] == QMI8658_CTRL7 && data[1] == QMI8658_DISABLE_ALL);
        ++faults;
        return ESP_ERR_TIMEOUT;
    }
    if (!on_tray && data[0] == QMI8658_CTRL7) assert(data[1] == QMI8658_DISABLE_ALL);
    assert(may_configure() || (data[0] == QMI8658_CTRL7 && data[1] == QMI8658_DISABLE_ALL));
    registers[data[0]] = data[1];
    if (data[0] == QMI8658_CTRL7) awake = data[1] != QMI8658_DISABLE_ALL;
    return ESP_OK;
}

esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t handle, const uint8_t *command, size_t command_size,
                                      uint8_t *data, size_t size, int timeout_ms)
{
    assert(attached && handle == registers && may_configure() && command_size == 1);
    unsigned reg = command[0];
    assert(reg + size <= sizeof(registers));
    if (reg >= QMI8658_STATUS0) {
        assert(on_tray && awake && timeout_ms > 0 && timeout_ms <= 20);
        assert((reg == QMI8658_STATUS0 && size == 1) || (reg == QMI8658_AX_L && size == 12));
    }
    if (reg == QMI8658_WHO_AM_I && scenario == DISCONNECTED) {
        ++faults;
        return ESP_ERR_TIMEOUT;
    }
    if (reg == QMI8658_AX_L && now >= 300) {
        if ((scenario == SINGLE_LOSS && !faults) || (scenario == OUTAGE && now < 2000)) {
            ++faults;
            return ESP_ERR_TIMEOUT;
        }
        if (scenario == LEAVE_DURING_READ) leave_tray();
    }
    memcpy(data, registers + reg, size);
    return ESP_OK;
}

static void put_axis(unsigned reg, int16_t raw)
{
    registers[reg] = (uint8_t)raw;
    registers[reg + 1] = (uint16_t)raw >> 8;
}

static void run_scenario(scenario_t next)
{
    scenario = next;
    now = notices = left_at = 0;
    faults = published = attachments = releases = recovered = deadlines = 0;
    attached = awake = false;
    on_tray = true;
    board_motion_request(true, true);
    if (!setjmp(parked)) run_worker(NULL);
    // Each scenario ends with an inactive session. A configured handle is
    // intentionally retained by the parked worker for the next visit.
    assert(!on_tray && !awake && deadlines == 1);
    assert(attachments == releases + (unsigned)attached);
    if (next == DISCONNECTED)
        assert(!attached && !published && attachments == 2 && now == LEAVE_DICE_MS);
    board_motion_sample_t stale;
    assert(!board_motion_read(&stale));
    if (next == STOP_FAULT) assert(faults == 4 && !awake && now > left_at && attachments == 3);
    if (next == SINGLE_LOSS) assert(faults == 1 && recovered > 0 && attachments == 1);
    if (next == OUTAGE) assert(faults > 1 && recovered > 0 && attachments == 2);
    if (next == LEAVE_DURING_WARMUP) assert(!published && left_at == 35 && now == left_at);
    if (next == LEAVE_DURING_READ) assert(published && now == left_at);
}

int main(void)
{
    registers[QMI8658_WHO_AM_I] = 0x05;
    registers[QMI8658_STATUS0] = 3;
    put_axis(QMI8658_AX_L, 4096); put_axis(QMI8658_AY_L, -8192); put_axis(QMI8658_AZ_L, -2048);
    put_axis(QMI8658_GX_L, 11520); put_axis(QMI8658_GY_L, -5760); put_axis(QMI8658_GZ_L, 2880);
    scenario = BOOT_OFF;
    awake = true; // MCU reset with both sensors left on.
    board_motion_request(false, false);
    board_motion_init();
    if (!setjmp(parked)) run_worker(NULL);
    assert(!awake && !published && attachments == 1 && !now);
    run_scenario(STOP_FAULT);
    run_scenario(SINGLE_LOSS);
    run_scenario(OUTAGE);
    run_scenario(DISCONNECTED);
    run_scenario(LEAVE_DURING_WARMUP);
    run_scenario(LEAVE_DURING_READ);
    puts("motion worker: saved Off, park retries, sample units, bus faults and interrupted sessions passed");
}
