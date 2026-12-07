#pragma once

#include "lvgl.h"
#include "esp_err.h"

lv_display_t *board_display_start(void);
esp_err_t board_display_set_brightness(uint8_t percent);

// Install while holding the LVGL adapter lock, before creating the app screens.
void board_display_optimize(lv_display_t *display);

// Arm the first-frame brightness change after building the initial UI and
// before starting the LVGL worker.
void board_display_reveal(lv_display_t *display);

// Present the next full-page redraw as one continuous panel window.
void board_display_present_frame(lv_display_t *display);

// Hint for the next refresh of an already invalidated, moving area. Coordinates
// are inclusive display pixels. Full-page motion wins over smaller requests.
void board_display_present_region(lv_display_t *display, const lv_area_t *area);

// Invalidate the old and new footprint together so a moving piece and the
// background it uncovers reach the panel in the same update.
static inline void board_display_present_motion(lv_obj_t *obj, const lv_area_t *old, const lv_area_t *next)
{
    lv_area_t bounds = {
        LV_MIN(old->x1, next->x1), LV_MIN(old->y1, next->y1),
        LV_MAX(old->x2, next->x2), LV_MAX(old->y2, next->y2),
    };
    lv_obj_invalidate_area(obj, &bounds);
    if (lv_obj_area_is_visible(obj, &bounds))
        board_display_present_region(lv_obj_get_display(obj), &bounds);
}
