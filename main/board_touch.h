#pragma once

#include "esp_lcd_touch.h"
#include "lvgl.h"

lv_indev_t *board_touch_register(lv_display_t *display, esp_lcd_touch_handle_t touch);
// Run on app_main after the independently serviced display and side key are ready.
void board_inputs_start(lv_display_t *display);

// LVGL task only. Never journal key coordinates while entering a secret.
void board_touch_private(bool active);
