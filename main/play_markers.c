#include "play_markers.h"
#include "play_gesture.h"
#include "ui_theme.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static void marker_label(const tracker_marker_t *marker, char label[static PLAY_MARKER_LABEL_SIZE])
{
    if (marker->kind == MARK_NUMBERED_ABILITY)
        snprintf(label, PLAY_MARKER_LABEL_SIZE, "%s %u", marker->name, (unsigned)marker->amount);
    else if (marker->amount == 1)
        snprintf(label, PLAY_MARKER_LABEL_SIZE, "%s", marker->name);
    else
        snprintf(label, PLAY_MARKER_LABEL_SIZE, "%s%s%u", marker->name,
                 PLAY_MARKER_MULTIPLIER, (unsigned)marker->amount);
}

void play_marker_summary(const tracker_record_t *record, char *summary, size_t size)
{
    if (!size) return;
    summary[0] = 0;
    char label[PLAY_MARKER_LABEL_SIZE];
    for (unsigned i = 0; i < record->used; ++i) {
        marker_label(&record->markers[i], label);
        size_t used = strlen(summary);
        snprintf(summary + used, size - used, "%s%s", used ? PLAY_MARKER_SEPARATOR : "", label);
    }
}

lv_obj_t *play_marker_row(lv_obj_t *list, unsigned index, int width, const char *text,
                          mtg_action_style_t style, lv_event_cb_t action, unsigned value)
{
    lv_obj_t *row = mtg_action(list, text, MTG_LIST_GUTTER, index * MTG_ROW_STEP,
                               width - 2 * MTG_LIST_GUTTER, MTG_ACTION_HEIGHT, style, NULL, 0);
    if (action) play_gesture_on_button(row, action, value);
    else lv_obj_set_clickable(row, false);
    return row;
}

void play_counter_row(lv_obj_t *list, unsigned index, int width, const char *name,
                      uint32_t amount, uint32_t selected, lv_event_cb_t action, unsigned value)
{
    char count[sizeof("4294967295 of 4294967295")];
    if (selected) snprintf(count, sizeof(count), "%" PRIu32 " of %" PRIu32, selected, amount);
    else snprintf(count, sizeof(count), "×%" PRIu32, amount);
    char label[TRACKER_NAME_SIZE + sizeof(count) + 3];
    snprintf(label, sizeof(label), "%s%s%s", name, selected ? "   " : " ", count);
    mtg_action_style_t style = selected ? MTG_ACTION_PRIMARY : MTG_ACTION_ABILITY;
    lv_obj_t *row = play_marker_row(list, index, width, label, style, action, value);
    mtg_action_keep_amount_visible(row, name, count);
}

bool play_marker_list_fit(lv_obj_t *list, unsigned count)
{
    if (!count) {
        lv_obj_set_hidden(list, true);
        return false;
    }
    return mtg_action_list_fit(list, (int)count * MTG_ROW_STEP - MTG_ROW_GAP);
}

lv_obj_t *play_marker_list(lv_obj_t *parent, const tracker_record_t *record, int x, int y,
                      int width, int height, lv_event_cb_t choose)
{
    lv_obj_t *list = mtg_action_list(parent, x, y, width, height);
    // Only expanded rows show the stack. Plain entries skip the reserved prefix.
    char row[sizeof(PLAY_COUNTER_PREFIX) - 1 + PLAY_MARKER_LABEL_SIZE] = PLAY_COUNTER_PREFIX;
    char *label = row + sizeof(PLAY_COUNTER_PREFIX) - 1;
    for (unsigned i = 0; i < record->used; ++i) {
        marker_label(&record->markers[i], label);
        const char *text = record->markers[i].kind == MARK_COUNTER ? row : label;
        play_marker_row(list, i, width, text, MTG_ACTION_ABILITY, choose, i);
    }
    if (play_marker_list_fit(list, record->used)) play_gesture_enable(list);
    return list;
}
