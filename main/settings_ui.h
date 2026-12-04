#pragma once

#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool (*set_brightness)(uint8_t percent);
    bool (*save_brightness)(uint8_t percent);
    // Persist this theme and refresh the other screens before returning success.
    bool (*save_theme)(uint8_t theme_id);
    lv_event_cb_t close;
} settings_ui_callbacks_t;

// The settings panel keeps a stable LVGL screen across all its submenus.
lv_obj_t *settings_ui_create(uint8_t saved_theme, uint8_t saved_brightness,
                             const settings_ui_callbacks_t *callbacks);

// Service external saves and discovery on the UI task.
bool settings_ui_brightness_preview(void);
void settings_ui_refresh(void);
