#include "board_touch.h"
#ifdef ESP_PLATFORM
#include "board_battery.h"
#include "board_preference_clock.h"
#endif
#include "board_diagnostics.h"
#include "board_motion.h"
#include "board_cst_report.h"
#include "esp_log.h"
#include "freertos/task.h"
#include "esp_lv_adapter.h"
#include "play_gesture.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_touch_cst9217.h"

enum { CONTACT_GRACE_MS = 75, RECOVERY_POLL_MS = 250, FIRST_PACKET_RETRY_MS = 15, TOUCH_XFER_MS = 10 };

static struct {
    lv_indev_t *pointer;
    lv_timer_t *recovery;
    esp_lcd_touch_point_data_t last;
    uint32_t last_valid, last_failed_poll;
    int32_t width, height;
    bool pressed, private_press;
    bool discard_until_up, failed_poll, first_packet_retry;
} contact;

static bool private_input;

void board_touch_private(bool active)
{
    private_input = active;
    if (active && contact.pressed) contact.private_press = true;
}

static void schedule_poll(uint32_t delay_ms)
{
    lv_timer_set_period(contact.recovery, delay_ms);
    lv_timer_reset(contact.recovery);
    lv_timer_resume(contact.recovery);
}

static void poll_after_fault(lv_timer_t *timer)
{
    if (!contact.discard_until_up) lv_timer_pause(timer); // One deferred IRQ at idle.
    esp_lv_adapter_touch_notify_interrupt(contact.pointer);
}

static uint32_t position(esp_lcd_touch_point_data_t point)
{
    return point.x | ((uint32_t)point.y << 16);
}

static esp_err_t read_touch(esp_lcd_touch_handle_t touch, esp_lcd_touch_point_data_t *points,
                            uint8_t *count, uint8_t capacity, void *ctx)
{
    (void)ctx;
    *count = 0;
    // Resetting the controller after repeated bus errors can raise another
    // IRQ. Reserve some UI time after a slow failure, even if IRQs keep arriving.
    uint32_t since_failure = lv_tick_elaps(contact.last_failed_poll);
    if (contact.failed_poll && since_failure < RECOVERY_POLL_MS) {
        if (lv_timer_get_paused(contact.recovery)) schedule_poll(RECOVERY_POLL_MS - since_failure);
        return ESP_OK;
    }
    contact.failed_poll = false;
    // A real IRQ arriving before the one-shot can supply the follow-up
    // instead. Consume it exactly once whichever source wakes this read.
    bool following_first = contact.first_packet_retry;
    if (following_first) {
        contact.first_packet_retry = false;
        lv_timer_pause(contact.recovery);
    }
    uint32_t scan_start = lv_tick_get();
    esp_err_t err = esp_lcd_touch_read_data(touch);
    if (err == ESP_OK) err = esp_lcd_touch_get_data(touch, points, count, capacity);
    if (err == ESP_OK && *count) {
        // The controller reports 12-bit coordinates. A mirrored zero can land
        // at the exclusive upper edge; anything farther away is a bad sample.
        if (points[0].x > contact.width || points[0].y > contact.height) err = ESP_FAIL;
        else {
            if (points[0].x == contact.width) --points[0].x;
            if (points[0].y == contact.height) --points[0].y;
        }
    }
    if (err == ESP_OK) {
        if (!*count) {
            if (contact.pressed && !contact.private_press) board_diagnostics_event(DIAG_UP, position(contact.last));
            contact.pressed = false;
            contact.discard_until_up = false;
            lv_timer_pause(contact.recovery);
            return ESP_OK;
        }
        // An IRQ can be lost while the display task is drawing. Once down, read
        // again on the next ordinary pointer tick so a lost lift cannot stick.
        if (contact.discard_until_up) {
            *count = 0;
        } else {
            lv_timer_pause(contact.recovery);
            esp_lv_adapter_touch_notify_interrupt(contact.pointer);
            play_gesture_set_sample_confirmed(contact.pointer, true);
            if (!contact.pressed) {
                // Keep the release private even if the editor disappears mid-contact.
                contact.private_press = private_input;
                if (!contact.private_press) board_diagnostics_event(DIAG_DOWN, position(points[0]));
            }
            contact.pressed = true;
            contact.last = points[0];
            contact.last_valid = lv_tick_get();
        }
        return ESP_OK;
    }

    board_diagnostics_event(DIAG_TOUCH_ERROR, (uint32_t)err);
    // A bad CST9217 packet leaves the last coordinates in the vendor driver.
    // Bridge a brief gap, then cancel the active widget without delivering a tap.
    *count = 0;
    if (contact.pressed) {
        play_gesture_set_sample_confirmed(contact.pointer, false);
        if (lv_tick_elaps(contact.last_valid) < CONTACT_GRACE_MS) {
            esp_lv_adapter_touch_notify_interrupt(contact.pointer);
            points[0] = contact.last;
            *count = 1;
            return ESP_OK;
        }
        board_diagnostics_event(DIAG_CANCELED, 0);
        lv_indev_wait_release(contact.pointer);
        contact.pressed = false;
        contact.discard_until_up = true;
    }
    if (contact.discard_until_up || lv_tick_elaps(scan_start) >= CONTACT_GRACE_MS) {
        contact.failed_poll = true;
        contact.last_failed_poll = lv_tick_get();
    }
    if (contact.discard_until_up) {
        // A failed scan can also consume the release IRQ. Keep trying slowly
        // through an outage until we see a real lift, even if the IRQ stays quiet.
        schedule_poll(RECOVERY_POLL_MS);
    } else if (!contact.failed_poll && !following_first) {
        // The first packet can be unreadable before the driver has seen any
        // down sample. One delayed look can recover a stationary finger.
        contact.first_packet_retry = true;
        schedule_poll(FIRST_PACKET_RETRY_MS);
    }
    return err;
}

lv_indev_t *board_touch_register(lv_display_t *display, esp_lcd_touch_handle_t touch)
{
    esp_lv_adapter_touch_config_t input = ESP_LV_ADAPTER_TOUCH_DEFAULT_CONFIG(display, touch);
    input.callbacks.custom_touch_read = read_touch;
    contact.width = lv_display_get_horizontal_resolution(display);
    contact.height = lv_display_get_vertical_resolution(display);
    contact.recovery = lv_timer_create(poll_after_fault, RECOVERY_POLL_MS, NULL);
    if (!contact.recovery) return NULL;
    lv_timer_pause(contact.recovery);
    contact.pointer = esp_lv_adapter_register_touch(&input);
    if (!contact.pointer) lv_timer_delete(contact.recovery);
    return contact.pointer;
}

static esp_err_t attach_touch(lv_display_t *display)
{
    // The BSP shares this bus with the IMU. Its touch helper leaves the I2C
    // timeout at zero, which makes a stuck bus lock block the LVGL task forever.
    esp_lcd_panel_io_i2c_config_t bus_config = ESP_LCD_TOUCH_IO_I2C_CST9217_CONFIG();
    bus_config.scl_speed_hz = CONFIG_BSP_I2C_CLK_SPEED_HZ;
    bus_config.transaction_timeout_ms = TOUCH_XFER_MS;
    esp_lcd_panel_io_handle_t io;
    esp_err_t err = esp_lcd_new_panel_io_i2c(bsp_i2c_get_handle(), &bus_config, &io);
    if (err != ESP_OK) return err;

    const esp_lcd_touch_config_t config = {
        .x_max = BSP_LCD_H_RES, .y_max = BSP_LCD_V_RES,
        .rst_gpio_num = BSP_LCD_TOUCH_RST, .int_gpio_num = BSP_LCD_TOUCH_INT,
        .levels = {.reset = 0, .interrupt = 0},
        .flags = {.swap_xy = 1, .mirror_y = 1},
    };
    esp_lcd_touch_handle_t touch;
    err = esp_lcd_touch_new_i2c_cst9217(io, &config, &touch);
    if (err == ESP_OK) {
        // The adapter also takes this recursive mutex internally. Publish the
        // recovery timer and pointer together before the first LVGL input scan.
        err = esp_lv_adapter_lock(-1);
        if (err == ESP_OK) {
            board_cst_report_prepare(touch);
            lv_indev_t *pointer = board_touch_register(display, touch);
            if (pointer) board_cst_report_attach(touch, pointer);
            esp_lv_adapter_unlock();
            if (pointer) return ESP_OK;
            err = ESP_FAIL;
        }
        esp_lcd_touch_del(touch);
    }
    esp_lcd_panel_io_del(io);
    return err;
}

static void wait_for_input_retry(const char *device, esp_err_t err)
{
    ESP_LOGW("input", "%s unavailable (%s), retrying in 2 s", device, esp_err_to_name(err));
    vTaskDelay(pdMS_TO_TICKS(2000));
}

void board_inputs_start(lv_display_t *display)
{
    // app_main can sleep here while the adapter continues to draw and service
    // KEY3. Initialize the shared bus before its other client starts using it.
    esp_err_t err;
    while ((err = bsp_i2c_init()) != ESP_OK) wait_for_input_retry("I2C bus", err);
    board_diagnostics_power();
#ifdef ESP_PLATFORM
    board_preference_clock_start();
    board_battery_start();
#endif
    err = attach_touch(display);
    board_motion_init();
    while (err != ESP_OK) {
        wait_for_input_retry("Touch", err);
        err = attach_touch(display);
    }
    ESP_LOGI("input", "Touch ready");
}
