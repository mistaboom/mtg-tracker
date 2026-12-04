// Exercise the production point reader and its independent ESP timer callback.
#include "board_cst_report.h"
#include "freertos/FreeRTOS.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct esp_lcd_touch_s {
    esp_lcd_panel_io_handle_t io;
    esp_lcd_touch_config_t config;
    struct {
        portMUX_TYPE lock;
        uint8_t points;
        esp_lcd_touch_point_data_t coords[1];
    } data;
    esp_err_t (*read_data)(esp_lcd_touch_handle_t);
};
#include "../../main/board_cst_report.c"

static struct esp_lcd_touch_s panel;
static unsigned pointer_token, wakes;
static lv_indev_t *const pointer = (lv_indev_t *)&pointer_token;
static esp_err_t tx_status, rx_status;
static unsigned tx_calls, rx_calls, now_ms, due_ms, falls, rises, fall_ms, rise_ms;
static bool pin_high, lack_timer, deny_arm;
static void (*timer_cb)(void *);
static uint8_t packet[10];

void vTaskDelay(TickType_t ms)
{
    assert(ms == 2);
    now_ms += ms;
}

bool esp_lv_adapter_touch_notify_interrupt(lv_indev_t *input)
{
    assert(input == pointer);
    ++wakes;
    return true;
}

esp_err_t esp_lcd_panel_io_tx_param(esp_lcd_panel_io_handle_t io, int command, const void *params, size_t size)
{
    assert(io == panel.io && command == 0xd0 && size == 1 && !*(const uint8_t *)params);
    ++tx_calls;
    if (tx_status != ESP_OK) now_ms += 10;
    return tx_status;
}

esp_err_t esp_lcd_panel_io_rx_param(esp_lcd_panel_io_handle_t io, int command, void *params, size_t size)
{
    assert(io == panel.io && command == -1 && size == sizeof(packet));
    ++rx_calls;
    if (rx_status != ESP_OK) now_ms += 10;
    else memcpy(params, packet, size);
    return rx_status;
}

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out)
{
    assert(args->dispatch_method == ESP_TIMER_TASK);
    if (lack_timer) return ESP_FAIL;
    timer_cb = args->callback;
    *out = &now_ms;
    return ESP_OK;
}

esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t us)
{
    assert(timer && !due_ms && us && !(us % 1000));
    if (deny_arm) {
        deny_arm = false;
        return ESP_FAIL;
    }
    due_ms = now_ms + us / 1000;
    return ESP_OK;
}

esp_err_t gpio_set_level(int pin, uint32_t value)
{
    assert(pin == GPIO_NUM_40);
    if (value && !pin_high) {
        ++rises;
        rise_ms = now_ms;
    }
    if (!value && pin_high) {
        ++falls;
        fall_ms = now_ms;
    }
    pin_high = value;
    return ESP_OK;
}

static void fire(void)
{
    assert(due_ms && due_ms >= now_ms);
    now_ms = due_ms;
    due_ms = 0;
    timer_cb(NULL);
}

static void fresh(bool no_timer)
{
    memset(&report, 0, sizeof(report));
    memset(&panel, 0, sizeof(panel));
    memset(packet, 0, sizeof(packet));
    tx_calls = rx_calls = wakes = falls = rises = now_ms = due_ms = 0;
    tx_status = rx_status = ESP_OK;
    pin_high = true;
    lack_timer = no_timer;
    deny_arm = false;
    timer_cb = NULL;
    panel.config.rst_gpio_num = GPIO_NUM_40;
    panel.io = &panel;
    board_cst_report_prepare(&panel);
    assert(!timer_cb && !due_ms && panel.read_data);
    board_cst_report_attach(&panel, pointer);
    assert(!due_ms && !wakes);
}

static void fail_until_reset(void)
{
    tx_status = ESP_ERR_TIMEOUT;
    unsigned before = tx_calls;
    assert(panel.read_data(&panel) == ESP_ERR_TIMEOUT && due_ms == now_ms + 15);
    for (unsigned i = 0; i < 6; ++i) assert(panel.read_data(&panel) == ESP_ERR_NOT_FINISHED);
    assert(tx_calls == before + 1 && pin_high);
    fire();
    assert(wakes == 1);
    assert(panel.read_data(&panel) == ESP_ERR_TIMEOUT && due_ms == now_ms + 1);
}

static void check_decoder(void)
{
    fresh(false);
    packet[6] = 0xab;
    // Exercise all 12 bits in each coordinate, including the mirrored-zero edge.
    for (unsigned x = 0; x < 4096; ++x) {
        unsigned y = 4095 - x;
        packet[0] = 0xf6;
        packet[1] = x >> 4;
        packet[2] = y >> 4;
        packet[3] = (x << 4) | (y & 15);
        packet[5] = 0x81;
        assert(panel.read_data(&panel) == ESP_OK && panel.data.points == 1);
        assert(panel.data.coords[0].x == x && panel.data.coords[0].y == y);
    }
    packet[6] = 0;
    assert(panel.read_data(&panel) == ESP_ERR_INVALID_RESPONSE && !due_ms && !falls);
    assert(panel.data.points == 1 && panel.data.coords[0].x == 4095);
    packet[6] = 0xab;
    packet[0] = 3;
    assert(panel.read_data(&panel) == ESP_OK && !panel.data.points);
    packet[0] = 6;
    packet[5] = 0x80;
    assert(panel.read_data(&panel) == ESP_OK && !panel.data.points);
}

static void check_reset(void)
{
    fresh(false);
    fail_until_reset();
    fire();
    assert(!pin_high && due_ms == now_ms + 10 && falls == 1);
    // No adapter read or LVGL activity occurs between the low and high edges.
    fire();
    assert(pin_high && rises == 1 && rise_ms == fall_ms + 10 && due_ms == now_ms + 100);
    assert(panel.read_data(&panel) == ESP_ERR_NOT_FINISHED);
    fire();
    assert(wakes == 2 && !due_ms);
    assert(panel.read_data(&panel) == ESP_ERR_TIMEOUT && !due_ms);
    assert(falls == 1 && rises == 1 && pin_high);
    tx_status = ESP_OK;
    packet[6] = 0xab;
    assert(panel.read_data(&panel) == ESP_OK && !panel.data.points && !due_ms);
}

int main(void)
{
    check_decoder();
    check_reset();

    fresh(false);
    rx_status = ESP_ERR_TIMEOUT;
    assert(panel.read_data(&panel) == ESP_ERR_TIMEOUT && tx_calls == 1 && rx_calls == 1 && now_ms == 12);
    fire();
    rx_status = ESP_OK;
    packet[6] = 0xab;
    assert(panel.read_data(&panel) == ESP_OK && !due_ms && !falls);

    fresh(true);
    tx_status = ESP_ERR_TIMEOUT;
    assert(panel.read_data(&panel) == ESP_ERR_TIMEOUT && !due_ms && !falls);
    tx_status = ESP_OK;
    packet[6] = 0xab;
    assert(panel.read_data(&panel) == ESP_OK && !wakes);

    fresh(false);
    fail_until_reset();
    deny_arm = true;
    fire();
    assert(falls == 1 && rises == 1 && pin_high && !due_ms && rise_ms == fall_ms);
    puts("CST9217 passed report decoding, bounded transfer, idle, retry and independent GPIO reset recovery.");
}
