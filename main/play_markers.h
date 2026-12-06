#pragma once
#include "tracker_state.h"
#include "ui_theme.h"

#define PLAY_MARKER_SEPARATOR ", "
#define PLAY_MARKER_MULTIPLIER " ×"
#define PLAY_COUNTER_PREFIX MTG_SYMBOL_COUNTER " "
enum {
    PLAY_MARKER_LABEL_SIZE = TRACKER_NAME_SIZE + sizeof(PLAY_MARKER_MULTIPLIER) - 1 + sizeof("65535") - 1,
    PLAY_MARKER_SUMMARY_SIZE = TRACKER_MARKERS * (PLAY_MARKER_LABEL_SIZE - 1)
                             + (TRACKER_MARKERS - 1) * (sizeof(PLAY_MARKER_SEPARATOR) - 1) + 1
};

// Quick Token describes the exact preset. Only the collapsed tracker combines sources.
typedef enum { PLAY_MARKERS_EXACT, PLAY_MARKERS_COLLAPSED } play_marker_view_t;
void play_marker_summary(const tracker_record_t *record, play_marker_view_t view,
                         char *summary, size_t size);
// Preview base (0) or counter (1) rows. Pass -1 to restore the theme.
void play_marker_highlight(const tracker_record_t *record, lv_obj_t *list, int source);
// Append rows to an mtg_action_list. A NULL action makes the row read-only.
// Fit once after all rows are added. The caller chooses whether a scrolling
// list participates in page gestures.
lv_obj_t *play_marker_row(lv_obj_t *list, unsigned index, int width, const char *text,
                          mtg_action_style_t style, lv_event_cb_t action, unsigned value);
void play_counter_row(lv_obj_t *list, unsigned index, int width, const char *name,
                      uint32_t amount, uint32_t selected, lv_event_cb_t action, unsigned value);
bool play_marker_list_fit(lv_obj_t *list, unsigned count);
lv_obj_t *play_marker_list(lv_obj_t *parent, const tracker_record_t *record, int x, int y,
                      int width, int height, lv_event_cb_t choose);
