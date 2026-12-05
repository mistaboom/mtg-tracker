#pragma once
#include "lvgl.h"
#include "tracker_state.h"

void tracker_quick_open(lv_obj_t *screen, tracker_state_t *tracker, lv_event_cb_t close);
void tracker_quick_refit(void);
void tracker_quick_refresh(bool returning);
