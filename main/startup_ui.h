#pragma once

#include "lvgl.h"
#include "update_status.h"

// The update overlay owns a single startup screen. Rebuild on a font change.
void startup_ui_create(lv_obj_t *parent, const update_snapshot_t *update);
void startup_ui_refresh(const update_snapshot_t *update);
