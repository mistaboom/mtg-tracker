#pragma once
#include "lvgl.h"

// Only entry and explicit retry can request discovery. Drawing and refreshing
// are safe on a restored Settings screen or after a shared font change.
void update_page_enter(void);
void update_page_leave(void);
void update_page_draw(lv_obj_t *screen, lv_event_cb_t back, lv_event_cb_t play, lv_event_cb_t power);
void update_page_refresh(void);
