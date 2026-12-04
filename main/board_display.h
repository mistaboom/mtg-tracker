#pragma once

#include "lvgl.h"
#include "esp_err.h"

lv_display_t *board_display_start(void);
esp_err_t board_display_set_brightness(uint8_t percent);

// Install while holding the LVGL adapter lock, before creating the app screens.
void board_display_optimize(lv_display_t *display);

// Present the next full-page redraw as one continuous panel window.
void board_display_present_frame(lv_display_t *display);
