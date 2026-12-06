#pragma once
#include "tracker_state.h"
#include "lvgl.h"

lv_obj_t *tracker_ui_create(tracker_state_t *state);
bool tracker_ui_playing(void);
bool tracker_ui_name_hidden(void);
void tracker_ui_hide_name(void);
bool tracker_ui_show_name(void);
void tracker_ui_reset(void);
void tracker_ui_replace(const tracker_record_t *next);
void tracker_ui_refresh(void);
void tracker_ui_balance_changed(void);
void tracker_ui_refit(void);
