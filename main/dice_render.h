#pragma once

#include "dice_roll.h"
#include "lvgl.h"

int32_t dice_render_preview_side(const dice_shape_t *shape, int32_t floor_side);

// Project the die into the floor rectangle in LVGL layer coordinates.
void dice_render_draw(lv_layer_t *layer, const lv_area_t *tray,
                      const dice_shape_t *shape, const dice_pose_t *pose);
