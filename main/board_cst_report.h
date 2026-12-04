#pragma once
#include "esp_lcd_touch.h"
#include "lvgl.h"

// The registered board touch handle and pointer remain live for the app lifetime.
void board_cst_report_prepare(esp_lcd_touch_handle_t touch);
void board_cst_report_attach(esp_lcd_touch_handle_t touch, lv_indev_t *pointer);
