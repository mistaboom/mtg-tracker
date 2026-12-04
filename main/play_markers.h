#pragma once
#include "tracker_state.h"
#include "ui_theme.h"
#include <limits.h>

#define PLAY_MARKER_SEPARATOR ", "
#define PLAY_MARKER_MULTIPLIER " ×"
enum {
    // An unsigned decimal value needs at most one digit per three bits plus one.
    PLAY_MARKER_AMOUNT_DIGITS = sizeof(((tracker_marker_t *)0)->amount) * CHAR_BIT / 3 + 1,
    PLAY_MARKER_LABEL_SIZE = TRACKER_NAME_SIZE + sizeof(PLAY_MARKER_MULTIPLIER) - 1 + PLAY_MARKER_AMOUNT_DIGITS,
    PLAY_MARKER_SUMMARY_SIZE = TRACKER_MARKERS * (PLAY_MARKER_LABEL_SIZE - 1)
                             + (TRACKER_MARKERS - 1) * (sizeof(PLAY_MARKER_SEPARATOR) - 1) + 1
};

void play_marker_summary(const tracker_record_t *record, char *summary, size_t size);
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

// Draw on a cleared view. Each edit commits the model and calls done.
void play_keyword_menu(lv_obj_t *parent, tracker_state_t *state, unsigned index,
                       bool allows_counter, void (*done)(void));

// Refresh the live marker menu after a credit. Leave number drafts untouched.
void play_keyword_refresh(lv_obj_t *parent);
