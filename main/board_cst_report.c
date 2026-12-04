// CST9217 point reports for the Waveshare ESP32-S3 2.16" board. The vendor
// constructor initializes the controller and retains ownership of the generic
// get_data path (axis transforms, strength, and track IDs).
#include "board_cst_report.h"
#include "driver/gpio.h"
#include "esp_lcd_panel_io.h"
#include "esp_lv_adapter_input.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>

enum { REPORT_SIZE = 10, REPORT_ACK = 0xab };
enum report_state { READY, WAIT_RETRY, RETRY, START_RESET, RESET_LOW, SETTLING, QUIET };
static struct {
    atomic_int state;
    esp_timer_handle_t timer;
    lv_indev_t *pointer;
} report;

static bool schedule_report(enum report_state state, unsigned ms)
{
    atomic_store(&report.state, state);
    if (report.timer && esp_timer_start_once(report.timer, ms * 1000ULL) == ESP_OK) return true;
    atomic_store(&report.state, QUIET);
    return false;
}

static void report_timer(void *arg)
{
    (void)arg;
    // Both edges belong to the short ESP timer task callback. LVGL can be
    // changing screens or rendering, and no input callback owns the low pulse.
    switch (atomic_load(&report.state)) {
    case WAIT_RETRY:
        atomic_store(&report.state, RETRY);
        break;
    case START_RESET:
        if (gpio_set_level(GPIO_NUM_40, 0) == ESP_OK && schedule_report(RESET_LOW, 10)) return;
        gpio_set_level(GPIO_NUM_40, 1); // Keep reset deasserted even on an arming failure.
        atomic_store(&report.state, QUIET);
        return;
    case RESET_LOW:
        gpio_set_level(GPIO_NUM_40, 1);
        schedule_report(SETTLING, 100);
        return;
    case SETTLING:
        atomic_store(&report.state, QUIET);
        break;
    default:
        return;
    }
    // This task-context API only gives the registered pointer's IRQ semaphore.
    esp_lv_adapter_touch_notify_interrupt(report.pointer);
}

static esp_err_t read_report(esp_lcd_touch_handle_t touch)
{
    enum report_state state = atomic_load(&report.state);
    if (state != READY && state != RETRY && state != QUIET) return ESP_ERR_NOT_FINISHED;

    uint8_t low_address = 0, packet[REPORT_SIZE];
    esp_err_t err = esp_lcd_panel_io_tx_param(touch->io, 0xd0, &low_address, 1);
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(2)); // D000 address-to-data delay in the vendor driver.
        err = esp_lcd_panel_io_rx_param(touch->io, -1, packet, sizeof(packet));
    }
    if (err != ESP_OK) {
        if (state == READY) schedule_report(WAIT_RETRY, 15);
        if (state == RETRY) schedule_report(START_RESET, 1);
        return err;
    }
    atomic_store(&report.state, READY);
    if (packet[6] != REPORT_ACK) return ESP_ERR_INVALID_RESPONSE;

    // Mirror the vendor's one-contact format. get_data is called only after
    // ESP_OK, so invalid or interrupted reads never publish cached coordinates.
    bool down = (packet[5] & 0x7f) && (packet[0] & 0x0f) == 6;
    portENTER_CRITICAL(&touch->data.lock);
    touch->data.points = down ? 1 : 0;
    if (down) {
        touch->data.coords[0].x = (packet[1] << 4) | (packet[3] >> 4);
        touch->data.coords[0].y = (packet[2] << 4) | (packet[3] & 0x0f);
    }
    portEXIT_CRITICAL(&touch->data.lock);
    return ESP_OK;
}

void board_cst_report_prepare(esp_lcd_touch_handle_t touch)
{
    // No resources until board_touch_register succeeds. All failed start
    // attempts can free the controller and retry without stale timer handles.
    touch->read_data = read_report;
}

void board_cst_report_attach(esp_lcd_touch_handle_t touch, lv_indev_t *pointer)
{
    report.pointer = pointer;
    atomic_store(&report.state, READY);
    // The app keeps this registered controller for the rest of the boot. If
    // the timer allocation fails, each touch IRQ can still read one report.
    const esp_timer_create_args_t timer = {
        .callback = report_timer, .dispatch_method = ESP_TIMER_TASK, .name = "cst_report",
    };
    if (touch->config.rst_gpio_num == GPIO_NUM_40 && !touch->config.levels.reset)
        (void)esp_timer_create(&timer, &report.timer);
}
