#pragma once
#include "esp_lcd_touch.h"
#include "lvgl.h"

typedef struct {
    void (*on_interrupt)(esp_lcd_touch_handle_t touch, void *ctx);
    esp_err_t (*custom_touch_read)(esp_lcd_touch_handle_t touch, esp_lcd_touch_point_data_t *points,
                                   uint8_t *count, uint8_t capacity, void *ctx);
    void *user_ctx;
} esp_lv_adapter_touch_callbacks_t;

typedef struct {
    lv_display_t *disp;
    esp_lcd_touch_handle_t handle;
    struct { float x, y; } scale;
    struct { int mode; uint8_t pointers; } multi_touch;
    esp_lv_adapter_touch_callbacks_t callbacks;
} esp_lv_adapter_touch_config_t;

#define ESP_LV_ADAPTER_TOUCH_DEFAULT_CONFIG(display, touch) \
    { .disp = (display), .handle = (touch), .scale = {1, 1}, .multi_touch = {0, 1} }

lv_indev_t *esp_lv_adapter_register_touch(const esp_lv_adapter_touch_config_t *config);
bool esp_lv_adapter_touch_notify_interrupt(lv_indev_t *touch);
