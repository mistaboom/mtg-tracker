// Exercise the board's input recovery through a real LVGL pointer and the
// tracker's numeric hold/repeat handler. Only the controller and IRQ adapter
// are simulated.
#include "board_touch.h"
#include "board_diagnostics.h"
#include "board_cst_report.h"
#include "board_motion.h"
#include "freertos/task.h"
#include <string.h>
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_touch_cst9217.h"
#include "esp_lv_adapter_input.h"
#include "play_gesture.h"
#include <assert.h>
#include <stdio.h>

enum { SCAN_MS = 15 };
typedef enum { GOOD, BAD_ACK, BAD_COORDINATES, BUS_BUSY } packet_t;
struct esp_lcd_touch_s {
    packet_t packet;
    bool down, cached_down;
    esp_lcd_touch_point_data_t point, cached;
    unsigned reads, coordinate_reads;
};
static struct esp_lcd_touch_s panel;
static esp_lv_adapter_touch_config_t config;
static lv_indev_t *pointer;
static lv_indev_state_t last_state;
static lv_point_t last_point;
static bool semaphore;
static int adjustments;
static unsigned presses, clicks, cancellations;
typedef enum { START_OK, FAIL_BUS, FAIL_IO, FAIL_CHIP, FAIL_LOCK, FAIL_POINTER } init_fault_t;
static init_fault_t init_fault;
static bool io_live, chip_live;
static unsigned timeout_ms, transport_errors;
static bool adapter_locked, bus_ready;
static unsigned motion_starts, boot_timers, retries;
static unsigned heartbeat_ticks, report_attach_count, report_prepare_count;

void board_cst_report_prepare(esp_lcd_touch_handle_t touch)
{
    assert(touch == &panel && chip_live && adapter_locked && !pointer);
    ++report_prepare_count;
}
void board_cst_report_attach(esp_lcd_touch_handle_t touch, lv_indev_t *indev)
{
    assert(touch == &panel && chip_live && adapter_locked && pointer && indev == pointer);
    assert(report_prepare_count > report_attach_count);
    ++report_attach_count;
}

esp_err_t esp_lv_adapter_lock(int32_t timeout_ms)
{
    assert(!adapter_locked && timeout_ms == -1 && chip_live);
    if (init_fault == FAIL_LOCK) return ESP_FAIL;
    adapter_locked = true;
    return ESP_OK;
}
void esp_lv_adapter_unlock(void) { assert(adapter_locked); adapter_locked = false; }
void board_motion_init(void) { assert(bus_ready && !adapter_locked); ++motion_starts; }

static void heartbeat(lv_timer_t *timer) { (void)timer; ++heartbeat_ticks; }


esp_err_t bsp_i2c_init(void)
{
    assert(!adapter_locked);
    if (init_fault == FAIL_BUS) return ESP_FAIL;
    bus_ready = true;
    return ESP_OK;
}
i2c_master_bus_handle_t bsp_i2c_get_handle(void) { return &panel; }

esp_err_t esp_lcd_new_panel_io_i2c(i2c_master_bus_handle_t bus, const esp_lcd_panel_io_i2c_config_t *cfg,
                                   esp_lcd_panel_io_handle_t *io)
{
    assert(bus == &panel && bus_ready && !io_live && !adapter_locked);
    assert(cfg->dev_addr == ESP_LCD_TOUCH_IO_I2C_CST9217_ADDRESS && cfg->flags.disable_control_phase);
    assert(cfg->lcd_cmd_bits == 8 && cfg->scl_speed_hz == CONFIG_BSP_I2C_CLK_SPEED_HZ);
    assert(cfg->transaction_timeout_ms > 0 && cfg->transaction_timeout_ms <= 20);
    timeout_ms = cfg->transaction_timeout_ms;
    if (init_fault == FAIL_IO) return ESP_FAIL;
    io_live = true;
    *io = &io_live;
    return ESP_OK;
}

esp_err_t esp_lcd_touch_new_i2c_cst9217(esp_lcd_panel_io_handle_t io, const esp_lcd_touch_config_t *cfg,
                                       esp_lcd_touch_handle_t *touch)
{
    assert(io == &io_live && io_live && !chip_live && !adapter_locked);
    assert(cfg->x_max == BSP_LCD_H_RES && cfg->y_max == BSP_LCD_V_RES);
    assert(cfg->rst_gpio_num == BSP_LCD_TOUCH_RST && cfg->int_gpio_num == BSP_LCD_TOUCH_INT);
    assert(!cfg->levels.reset && !cfg->levels.interrupt);
    assert(cfg->flags.swap_xy && cfg->flags.mirror_y && !cfg->flags.mirror_x);
    if (init_fault == FAIL_CHIP) return ESP_FAIL;
    chip_live = true;
    *touch = &panel;
    return ESP_OK;
}

esp_err_t esp_lcd_touch_del(esp_lcd_touch_handle_t touch)
{
    assert(touch == &panel && chip_live && io_live && !adapter_locked);
    chip_live = false;
    return ESP_OK;
}

esp_err_t esp_lcd_panel_io_del(esp_lcd_panel_io_handle_t io)
{
    assert(io == &io_live && io_live && !chip_live && !adapter_locked);
    io_live = false;
    return ESP_OK;
}

esp_err_t esp_lcd_touch_read_data(esp_lcd_touch_handle_t touch)
{
    ++touch->reads;
    if (touch->packet == BUS_BUSY) {
        // Waveshare retries five locked address writes with 3 ms gaps, then
        // resets with 110 ms and 60 ms waits in its read_reg and read_data paths.
        lv_tick_inc(5 * (timeout_ms + 3) + 110 + 60);
        ++transport_errors;
        return ESP_FAIL;
    }
    // The CST9217 returns before updating its stored coordinates on bad ACK.
    if (touch->packet == BAD_ACK) return ESP_FAIL;
    touch->cached = touch->point;
    touch->cached_down = touch->down;
    return ESP_OK;
}

esp_err_t esp_lcd_touch_get_data(esp_lcd_touch_handle_t touch, esp_lcd_touch_point_data_t *points,
                                 uint8_t *count, uint8_t capacity)
{
    assert(capacity);
    ++touch->coordinate_reads;
    if (touch->packet == BAD_COORDINATES) return ESP_FAIL;
    *count = touch->cached_down ? 1 : 0;
    if (*count) points[0] = touch->cached;
    return ESP_OK;
}

bool esp_lv_adapter_touch_notify_interrupt(lv_indev_t *indev)
{
    assert(indev == pointer);
    bool was_available = semaphore;
    semaphore = true;
    return !was_available;
}

static void adapter_scan(lv_indev_t *indev, lv_indev_data_t *data)
{
    assert(indev == pointer);
    // Single-pointer espressif adapter: a zero-wait take consumes one pending
    // wakeup. Without one, LVGL sees the adapter's previous coordinate/state.
    if (semaphore) {
        semaphore = false;
        esp_lcd_touch_point_data_t points[5] = {0};
        uint8_t count = 0;
        esp_err_t err = config.callbacks.custom_touch_read(config.handle, points, &count,
                                                            5, config.callbacks.user_ctx);
        if (err == ESP_OK && count) {
            last_point = (lv_point_t){points[0].x, points[0].y};
            last_state = LV_INDEV_STATE_PRESSED;
        } else {
            last_state = LV_INDEV_STATE_RELEASED;
        }
    }
    data->point = last_point;
    data->state = last_state;
}

lv_indev_t *esp_lv_adapter_register_touch(const esp_lv_adapter_touch_config_t *input)
{
    assert(adapter_locked && input->disp && input->handle == &panel && input->callbacks.custom_touch_read);
    assert(input->multi_touch.pointers == 1 && input->scale.x == 1 && input->scale.y == 1);
    if (init_fault == FAIL_POINTER) return NULL;
    config = *input;
    pointer = lv_indev_create();
    lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(pointer, input->disp);
    lv_indev_set_read_cb(pointer, adapter_scan);
    lv_timer_set_period(lv_indev_get_read_timer(pointer), SCAN_MS);
    return pointer;
}

static void advance(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += SCAN_MS) {
        lv_tick_inc(SCAN_MS);
        lv_timer_handler();
    }
}

static void adjust(play_gesture_action_t action, int delta)
{
    assert(action == PLAY_ADJUST_COUNT);
    adjustments += delta;
}

static void count_event(lv_event_t *event)
{
    switch (lv_event_get_code(event)) {
    case LV_EVENT_PRESSED: ++presses; break;
    case LV_EVENT_CLICKED: ++clicks; break;
    case LV_EVENT_PRESS_LOST: ++cancellations; break;
    default: break;
    }
}

static void press(void)
{
    panel.point = (esp_lcd_touch_point_data_t){.x = 25, .y = 8};
    panel.down = true;
    semaphore = true;
    advance(SCAN_MS);
    assert(lv_indev_get_state(pointer) == LV_INDEV_STATE_PRESSED);
}

static void lift_without_irq(void)
{
    panel.down = false;
    advance(SCAN_MS);
    assert(lv_indev_get_state(pointer) == LV_INDEV_STATE_RELEASED);
}

static void assert_idle(void)
{
    unsigned before = panel.reads;
    advance(1500);
    assert(panel.reads == before);
}

static void test_first_packet(void)
{
    panel.point = (esp_lcd_touch_point_data_t){.x = 25, .y = 8};
    panel.down = true;
    panel.packet = BAD_ACK;
    unsigned initial_clicks = clicks;
    unsigned before = panel.reads;
    semaphore = true;
    advance(SCAN_MS);
    assert(panel.reads == before + 1 && lv_indev_get_state(pointer) == LV_INDEV_STATE_RELEASED);
    panel.packet = GOOD; // No second hardware IRQ while the finger stays down.
    advance(60);
    assert(lv_indev_get_state(pointer) == LV_INDEV_STATE_PRESSED);
    lift_without_irq();
    assert(clicks == initial_clicks + 1);
    assert_idle();

    for (unsigned persistent = 0; persistent < 2; ++persistent) {
        before = panel.reads;
        panel.packet = BAD_ACK;
        semaphore = true;
        advance(SCAN_MS);
        if (!persistent) panel.packet = GOOD; // A genuine empty follow-up.
        advance(90);
        assert(panel.reads == before + 2 && lv_indev_get_state(pointer) == LV_INDEV_STATE_RELEASED);
        assert(clicks == initial_clicks + 1);
        assert_idle();
    }
    panel.packet = GOOD;
    press();
    lift_without_irq();
    assert(clicks == initial_clicks + 2);
    assert_idle();
}

static unsigned recorded_edges;
void board_diagnostics_event(diagnostic_event_t event, uint32_t value)
{
    (void)value;
    if (event == DIAG_DOWN || event == DIAG_UP) ++recorded_edges;
}

static void test_private_input(void)
{
    unsigned before = recorded_edges;
    board_touch_private(true);
    press();
    lift_without_irq();
    press();
    board_touch_private(false); // The editor disappeared with the contact held.
    lift_without_irq();
    assert(recorded_edges == before);
    press();
    lift_without_irq();
    assert(recorded_edges == before + 2);
}

static void test_edges(void)
{
    panel.down = true;
    panel.point = (esp_lcd_touch_point_data_t){.x = 4095, .y = 4};
    semaphore = true;
    advance(SCAN_MS);
    assert(lv_indev_get_state(pointer) == LV_INDEV_STATE_RELEASED);
    panel.point = (esp_lcd_touch_point_data_t){.x = 80, .y = 80};
    semaphore = true;
    advance(SCAN_MS);
    lv_point_t observed;
    lv_indev_get_point(pointer, &observed);
    assert(lv_indev_get_state(pointer) == LV_INDEV_STATE_PRESSED && observed.x == 79 && observed.y == 79);
    lift_without_irq();
    assert_idle();
}

static void test_isolated_failures(void)
{
    int before = adjustments;
    unsigned before_clicks = clicks, before_presses = presses;
    press();
    unsigned old_reads = panel.coordinate_reads;
    panel.packet = BAD_ACK;
    advance(SCAN_MS);
    assert(panel.coordinate_reads == old_reads);
    assert(lv_indev_get_state(pointer) == LV_INDEV_STATE_PRESSED);
    // Failed coordinate retrieval must also preserve the last good point.
    panel.point.x += 6;
    panel.packet = BAD_COORDINATES;
    advance(SCAN_MS);
    lv_point_t current;
    lv_indev_get_point(pointer, &current);
    assert(current.x == 25 && current.y == 8 && clicks == before_clicks);
    panel.packet = GOOD;
    advance(SCAN_MS);
    lv_indev_get_point(pointer, &current);
    assert(current.x == panel.point.x && current.y == panel.point.y);
    lift_without_irq();
    assert(presses == before_presses + 1 && clicks == before_clicks + 1);
    assert(adjustments == before + 1);
    assert_idle();
}

static void test_outage(bool recover_while_held)
{
    int before = adjustments;
    unsigned before_clicks = clicks, before_presses = presses, before_losses = cancellations;
    press();
    panel.packet = BAD_ACK;
    advance(1500); // Long enough for multiple numeric repeats on a stuck press.
    assert(lv_indev_get_state(pointer) == LV_INDEV_STATE_RELEASED && panel.cached_down);
    assert(presses == before_presses + 1 && cancellations == before_losses + 1);
    assert(clicks == before_clicks && adjustments == before);

    unsigned bus_reads = panel.reads;
    advance(1200);
    // An unconfirmed contact must be checked occasionally without hammering the bus.
    assert(panel.reads > bus_reads && panel.reads - bus_reads < 20);
    panel.packet = GOOD;
    if (recover_while_held) {
        bus_reads = panel.reads;
        advance(1050);
        assert(panel.reads - bus_reads < 8); // A discarded held contact also stays slow.
        assert(lv_indev_get_state(pointer) == LV_INDEV_STATE_RELEASED);
        assert(presses == before_presses + 1 && adjustments == before);
    }
    panel.down = false;
    advance(750); // Both the lift interrupt and all recovery interrupts are lost.
    assert(!panel.cached_down);
    assert(clicks == before_clicks && adjustments == before);
    assert_idle();
    press();
    lift_without_irq();
    assert(presses == before_presses + 2 && clicks == before_clicks + 1);
    assert(adjustments == before + 1);
}

static void test_hold_thresholds(void)
{
    int before = adjustments;
    press();
    advance(570);
    panel.packet = BAD_ACK;
    advance(45); // The first hold would fall inside the unconfirmed interval.
    assert(adjustments == before);
    panel.packet = GOOD;
    advance(SCAN_MS);
    assert(adjustments == before + 10);
    advance(465);
    panel.packet = BAD_COORDINATES;
    advance(45); // An established repeating hold must also wait for confirmation.
    assert(adjustments == before + 10);
    panel.packet = GOOD;
    advance(SCAN_MS);
    assert(adjustments == before + 20);
    lift_without_irq();
    assert(adjustments == before + 20);

    press();
    advance(570);
    panel.down = false;
    panel.packet = BAD_ACK;
    advance(45);
    assert(adjustments == before + 20);
    panel.packet = GOOD;
    lift_without_irq();
    assert(adjustments == before + 21); // A brief unreadable lift is still one tap.

    press();
    advance(570);
    panel.down = false;
    panel.packet = BAD_ACK;
    advance(900);
    panel.packet = GOOD;
    advance(750);
    assert(adjustments == before + 21); // A long outage cancels without an edit.
    assert_idle();

    press();
    advance(1605); // 600, 1100 and 1600 ms; the latter two fall between scans.
    assert(adjustments == before + 51);
    lv_tick_inc(2200);
    lv_timer_handler();
    assert(adjustments == before + 61);
    advance(420);
    lift_without_irq();
    assert(adjustments == before + 61); // A delayed UI scan cannot repay missed repeats.
}

static void test_slow_bus_at_idle(void)
{
    int previous = adjustments;
    panel.packet = BUS_BUSY;
    semaphore = true;
    advance(SCAN_MS);
    assert(transport_errors == 1);
    unsigned before = panel.reads;
    advance(1000);
    assert(panel.reads == before); // No self-poll solely because an idle read failed.
    for (unsigned i = 0; i < 60; ++i) {
        semaphore = true; // Simulate a fresh reset IRQ at every pointer scan.
        advance(SCAN_MS);
    }
    assert(transport_errors >= 3 && transport_errors <= 5);
    // A healthy press arrives during the cooldown. One deferred scan can
    // observe it even if the controller raises no additional IRQ.
    panel.packet = GOOD;
    panel.point = (esp_lcd_touch_point_data_t){.x = 25, .y = 8};
    panel.down = semaphore = true;
    advance(330);
    assert(lv_indev_get_state(pointer) == LV_INDEV_STATE_PRESSED);
    lift_without_irq();
    assert(adjustments == previous + 1);
    assert_idle();
}

static void test_slow_bus_during_press(void)
{
    int previous = adjustments;
    unsigned before = transport_errors;
    press();
    advance(540);
    panel.packet = BUS_BUSY;
    advance(SCAN_MS);
    assert(transport_errors == before + 1 && adjustments == previous);
    assert(lv_indev_get_state(pointer) == LV_INDEV_STATE_RELEASED);
    before = transport_errors;
    for (unsigned i = 0; i < 60; ++i) {
        semaphore = true;
        advance(SCAN_MS);
    }
    assert(transport_errors > before && transport_errors - before <= 4);
    panel.packet = GOOD;
    panel.down = false;
    advance(550);
    assert(!panel.cached_down && adjustments == previous);
    assert_idle();
    press();
    lift_without_irq();
    assert(adjustments == previous + 1);
}

static unsigned count_timers(void)
{
    unsigned count = 0;
    for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) ++count;
    return count;
}

void vTaskDelay(TickType_t ticks)
{
    assert(ticks == pdMS_TO_TICKS(2000) && !adapter_locked);
    assert(!chip_live && !io_live && !pointer && count_timers() == boot_timers);
    assert(motion_starts == (init_fault == FAIL_BUS ? 0u : 1u));
    unsigned before = heartbeat_ticks;
    advance(2000);
    assert(heartbeat_ticks > before); // The UI task and KEY3 service continue.
    ++retries;
    assert(init_fault >= FAIL_BUS && init_fault <= FAIL_POINTER);
    init_fault = init_fault == FAIL_POINTER ? START_OK : init_fault + 1;
}

int main(int argc, char **argv)
{
    lv_init();
    lv_display_t *display = lv_display_create(80, 80);
    // No drawing is necessary, but hit testing uses genuine LVGL layout.
    lv_timer_pause(lv_display_get_refr_timer(display));
    lv_obj_t *target = lv_screen_active();
    play_gesture_attach(target, PLAY_GESTURE_COUNT, adjust);
    lv_obj_add_event_cb(target, count_event, LV_EVENT_ALL, NULL);
    lv_obj_update_layout(target);
    lv_timer_t *service = lv_timer_create(heartbeat, 100, NULL);
    assert(service);
    boot_timers = count_timers();
    bool healthy = argc == 2 && !strcmp(argv[1], "--healthy");
    assert(argc == 1 || healthy);
    init_fault = healthy ? START_OK : FAIL_BUS;
    board_inputs_start(display);
    assert(pointer && io_live && chip_live && !adapter_locked && motion_starts == 1);
    assert(retries == (healthy ? 0u : FAIL_POINTER));
    assert(report_attach_count == 1 && report_prepare_count == (healthy ? 1u : 2u));
    lv_timer_delete(service);
    assert_idle();
    test_first_packet();
    test_edges();
    test_private_input();
    // Cross LVGL's tick rollover during an interrupted contact.
    lv_tick_inc(UINT32_MAX - lv_tick_get() - 24);
    test_isolated_failures();
    test_slow_bus_at_idle();
    test_slow_bus_during_press();
    test_outage(false);
    test_outage(true);
    test_hold_thresholds();
    lv_deinit();
    puts("Touch passed startup cleanup, stuck I2C, IRQ storms, bad ACK, coordinate errors and contact recovery.");
    return 0;
}
