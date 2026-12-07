#pragma once

#include "battery.h"
#include "lvgl.h"

enum { BATTERY_MARK_WIDTH = 35, BATTERY_MARK_HEIGHT = 16 };
void battery_ui_draw(lv_layer_t *layer, int left, int y, int scale, uint8_t count,
                     bool charging, lv_color_t color);

// Call on the LVGL task. The same symbol stays in place across screens and dialogs.
void battery_ui_update(battery_icon_t icon);
