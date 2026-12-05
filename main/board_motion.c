#include "board_motion.h"
#include "board_power_bus.h"

#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "qmi8658.h"

enum { SAMPLE_MS = 20, WARMUP_MS = 180, FRESH_TIMEOUT_MS = 400, RETRY_MS = 5000, BUFFER_SIZE = 12 };
static const char *const TAG = "board_motion";
static TaskHandle_t worker;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static board_motion_sample_t pending[BUFFER_SIZE];
static unsigned head, count;
static uint32_t generation; // Odd while a Dice session is active.

uint32_t board_motion_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void board_motion_request(bool enabled, bool visiting)
{
    bool active = enabled && visiting;
    portENTER_CRITICAL(&lock);
    // Generation zero reserves the startup diagnostic. Off skips that sample,
    // including when requested before the bus or worker has started.
    bool skip_probe = !enabled && !generation;
    bool changed = skip_probe || (bool)(generation & 1u) != active;
    if (changed) {
        generation += skip_probe ? 2 : 1;
        head = count = 0;
    }
    TaskHandle_t task = worker;
    portEXIT_CRITICAL(&lock);
    if (changed && task) xTaskNotifyGive(task);
}

bool board_motion_read(board_motion_sample_t *sample)
{
    portENTER_CRITICAL(&lock);
    bool available = count != 0;
    if (available) {
        *sample = pending[head];
        head = (head + 1) % BUFFER_SIZE;
        --count;
    }
    portEXIT_CRITICAL(&lock);
    return available;
}

static uint32_t session(void)
{
    portENTER_CRITICAL(&lock);
    uint32_t value = generation;
    portEXIT_CRITICAL(&lock);
    return value;
}

static void publish(uint32_t started, const board_motion_sample_t *sample)
{
    portENTER_CRITICAL(&lock);
    // A slow transfer may complete after a switch away and back.
    if (started == generation) {
        pending[(head + count) % BUFFER_SIZE] = *sample;
        if (count == BUFFER_SIZE) head = (head + 1) % BUFFER_SIZE;
        else ++count;
    }
    portEXIT_CRITICAL(&lock);
}

// A pending notification can predate this wait. Honor the full delay in
// the same session, and wake immediately if the UI leaves the tray.
static bool wait_in_session(uint32_t started, uint32_t ms)
{
    TickType_t begin = xTaskGetTickCount();
    TickType_t delay = pdMS_TO_TICKS(ms);
    while (session() == started) {
        TickType_t elapsed = xTaskGetTickCount() - begin;
        if (elapsed >= delay) return true;
        ulTaskNotifyTake(pdTRUE, delay - elapsed);
    }
    return false;
}

static esp_err_t read_registers(qmi8658_dev_t *imu, uint8_t reg, uint8_t *data, size_t size)
{
    // Touch uses this same bus. Limit a sampling transfer to one poll period.
    return i2c_master_transmit_receive(imu->dev_handle, &reg, 1, data, size, SAMPLE_MS);
}

static int16_t axis(const uint8_t *bytes)
{
    return (int16_t)((uint16_t)bytes[0] | (uint16_t)bytes[1] << 8);
}

static esp_err_t read_sample(qmi8658_dev_t *imu, board_motion_sample_t *sample)
{
    uint8_t status;
    esp_err_t err = read_registers(imu, QMI8658_STATUS0, &status, 1);
    if (err != ESP_OK) return err;
    if ((status & 3u) != 3u) return ESP_ERR_NOT_FINISHED; // STATUS0.aDA and gDA

    // The six axes are adjacent. The vendor's general-purpose read also
    // transfers temperature and a hardware timestamp that this app doesn't use.
    uint8_t axes[12];
    err = read_registers(imu, QMI8658_AX_L, axes, sizeof(axes));
    if (err != ESP_OK) return err;
    int16_t ax = axis(axes), ay = axis(axes + 2), az = axis(axes + 4);
    if (ax == INT16_MIN && ay == INT16_MIN && az == INT16_MIN) return ESP_ERR_NOT_FINISHED;

    float g_per_lsb = 1.0f / imu->accel_lsb_div;
    float rad_per_lsb = (M_PI / 180.0f) / imu->gyro_lsb_div;
    // Screen Y is reflected. An axial vector uses the opposite signs.
    *sample = (board_motion_sample_t){
        .time_ms = board_motion_now_ms(),
        .x_g = ax * g_per_lsb, .y_g = -ay * g_per_lsb, .z_g = az * g_per_lsb,
        .gyro_x_rad_s = -axis(axes + 6) * rad_per_lsb,
        .gyro_y_rad_s = axis(axes + 8) * rad_per_lsb,
        .gyro_z_rad_s = -axis(axes + 10) * rad_per_lsb,
    };
    return ESP_OK;
}

static esp_err_t wake(qmi8658_dev_t *imu, uint32_t started, board_motion_sample_t *first)
{
    esp_err_t err = qmi8658_enable_sensors(imu, QMI8658_ENABLE_ACCEL | QMI8658_ENABLE_GYRO);
    if (err != ESP_OK) return err;
    // Allow 150 ms plus three conversions for gyro startup (QMI8658A).
    // Clear the latched status after settling, then wait for fresh data.
    if (!wait_in_session(started, WARMUP_MS)) return ESP_ERR_NOT_FINISHED;
    uint8_t stale;
    err = read_registers(imu, QMI8658_STATUS0, &stale, 1);
    if (err != ESP_OK) return err;
    uint32_t start = board_motion_now_ms();
    do {
        if (!wait_in_session(started, SAMPLE_MS)) return ESP_ERR_NOT_FINISHED;
        err = read_sample(imu, first);
        if (err == ESP_OK && (first->x_g != 0 || first->y_g != 0 || first->z_g != 0)) return ESP_OK;
    } while (board_motion_now_ms() - start < FRESH_TIMEOUT_MS);
    return err == ESP_OK || err == ESP_ERR_NOT_FINISHED ? ESP_ERR_TIMEOUT : err;
}

// Worker only. Retain a failed shutdown across a lost bus and UI transitions.
static bool stop_pending = true;

static esp_err_t stop_sensors(qmi8658_dev_t *imu)
{
    // A transient failed sleep write must not leave the sensors running on exit.
    esp_err_t err = qmi8658_enable_sensors(imu, QMI8658_DISABLE_ALL);
    if (err != ESP_OK) err = qmi8658_enable_sensors(imu, QMI8658_DISABLE_ALL);
    stop_pending = err != ESP_OK;
    return err;
}

static esp_err_t release_handle(qmi8658_dev_t *imu)
{
    if (!imu->dev_handle) return ESP_OK;
    esp_err_t err = i2c_master_bus_rm_device(imu->dev_handle);
    if (err == ESP_OK) imu->dev_handle = NULL;
    return err;
}

static esp_err_t configure(qmi8658_dev_t *imu)
{
    esp_err_t err = release_handle(imu);
    if (err != ESP_OK) return err;
    // The vendor initializer unconditionally turns on both sensors. Attach
    // without enabling either, including after a warm reset with Motion off.
    imu->dev_handle = power_attach(bsp_i2c_get_handle(), QMI8658_ADDRESS_HIGH);
    if (!imu->dev_handle) return ESP_FAIL;
    uint8_t who;
    err = qmi8658_get_who_am_i(imu, &who);
    if (err != ESP_OK || who != 0x05) return err == ESP_OK ? ESP_ERR_NOT_FOUND : err;
    err = stop_sensors(imu);
    // Auto-increment and little endian match the adjacent six-axis read.
    if (err == ESP_OK) err = qmi8658_write_register(imu, QMI8658_CTRL1, 0x40);
    if (err == ESP_OK) err = qmi8658_set_accel_range(imu, QMI8658_ACCEL_RANGE_8G);
    if (err == ESP_OK) err = qmi8658_set_gyro_range(imu, QMI8658_GYRO_RANGE_512DPS);
    if (err == ESP_OK) err = qmi8658_set_accel_odr(imu, QMI8658_ACCEL_ODR_125HZ);
    if (err == ESP_OK) err = qmi8658_set_gyro_odr(imu, QMI8658_GYRO_ODR_125HZ);
    return err;
}

static bool check_imu(qmi8658_dev_t *imu, esp_err_t err)
{
    if (err == ESP_OK) return true;
    ESP_LOGW(TAG, "Motion sensor unavailable (%s); tap remains available", esp_err_to_name(err));
    // The driver can attach its device before failing the ID check. Release
    // our handle only; the BSP retains ownership of the touch bus.
    release_handle(imu);
    return false;
}

static esp_err_t stream(qmi8658_dev_t *imu, uint32_t started)
{
    board_motion_sample_t sample;
    esp_err_t err = wake(imu, started, &sample);
    uint32_t last_good = board_motion_now_ms();
    if (err == ESP_OK) {
        if (started & 1u) publish(started, &sample);
        else ESP_LOGI(TAG, "QMI8658 addr=0x%02x; fresh XYZ (mg) = (%d,%d,%d), gyro (mrad/s) = (%d,%d,%d)",
                      QMI8658_ADDRESS_HIGH, (int)(sample.x_g * 1000),
                      (int)(sample.y_g * 1000), (int)(sample.z_g * 1000),
                      (int)(sample.gyro_x_rad_s * 1000), (int)(sample.gyro_y_rad_s * 1000),
                      (int)(sample.gyro_z_rad_s * 1000));
    }
    while (err == ESP_OK && (started & 1u) && wait_in_session(started, SAMPLE_MS)) {
        err = read_sample(imu, &sample);
        if (err == ESP_OK) {
            last_good = sample.time_ms;
            publish(started, &sample);
        } else if (board_motion_now_ms() - last_good < FRESH_TIMEOUT_MS) {
            err = ESP_OK; // A missed conversion or bus transfer can recover on the next poll.
        } else if (err == ESP_ERR_NOT_FINISHED) {
            err = ESP_ERR_TIMEOUT;
        }
    }
    esp_err_t stopped = stop_sensors(imu);
    // A screen transition during warmup leaves the configured handle reusable.
    return err == ESP_OK || err == ESP_ERR_NOT_FINISHED ? stopped : err;
}

static void sample_task(void *unused)
{
    (void)unused;
    qmi8658_dev_t imu = {0};
    bool ready = false;
    for (;;) {
        uint32_t started = session();
        // Explicitly park at startup even if Off. Only sample for an enabled
        // boot diagnostic (generation zero) or a live Dice session.
        if (!ready && ((started & 1u) || stop_pending))
            ready = check_imu(&imu, configure(&imu));
        if (ready && (!started || (started & 1u)) && session() == started)
            ready = check_imu(&imu, stream(&imu, started));
        // Once parked, do no more bus work until Dice requests samples.
        if (!ready && ((started & 1u) || stop_pending) && wait_in_session(started, RETRY_MS)) continue;
        while (session() == started) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
}

void board_motion_init(void)
{
    if (worker) return;
    TaskHandle_t task;
    if (xTaskCreate(sample_task, "board_motion", 4096, NULL, 3, &task) != pdPASS) {
        ESP_LOGW(TAG, "Motion worker unavailable; tap remains available");
        return;
    }
    portENTER_CRITICAL(&lock);
    worker = task;
    portEXIT_CRITICAL(&lock);
    xTaskNotifyGive(task); // Also observe a request racing task creation.
}
