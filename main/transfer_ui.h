#pragma once

#include "lvgl.h"

// Prepare the left neighbor before the slide takes its snapshot.
lv_obj_t *transfer_ui_create(lv_event_cb_t play, lv_event_cb_t power);
void transfer_ui_prepare(void);
bool transfer_ui_can_leave(void);
bool transfer_ui_can_quick(void);
// These shortcuts only edit the draft. Sending still requires the review page.
void transfer_ui_quick(lv_obj_t *menu, lv_event_cb_t close);
// Service on every screen, including Settings and Dice.
bool transfer_ui_overlay_active(void);
void transfer_ui_refresh(void);
void transfer_ui_refit(void);
