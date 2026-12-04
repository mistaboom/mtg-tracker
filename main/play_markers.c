#include "play_markers.h"
#include "play_gesture.h"
#include "ui_theme.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

// Numbered abilities are individual instances. Ordinary abilities and counters
// sharing a name use one total in the position of their earliest entry.
static const char *marker_label(const tracker_record_t *record, unsigned index,
                                char label[static PLAY_MARKER_LABEL_SIZE])
{
    const tracker_marker_t *marker = &record->markers[index];
    const char *name = marker->name;
    if (marker->kind == MARK_NUMBERED_ABILITY) {
        snprintf(label, PLAY_MARKER_LABEL_SIZE, "%s %u", name, (unsigned)marker->amount);
        return label;
    }
    for (unsigned i = 0; i < index; ++i) {
        const tracker_marker_t *previous = &record->markers[i];
        if (previous->kind != MARK_NUMBERED_ABILITY && !strcmp(previous->name, name)) return NULL;
    }
    uint32_t amount = tracker_marker_value(record, index);
    if (amount <= 1) return name;
    snprintf(label, PLAY_MARKER_LABEL_SIZE, "%s%s%" PRIu32, name, PLAY_MARKER_MULTIPLIER, amount);
    return label;
}

void play_marker_summary(const tracker_record_t *record, char *summary, size_t size)
{
    if (!size) return;
    summary[0] = 0;
    char label[PLAY_MARKER_LABEL_SIZE];
    for (unsigned i = 0; i < record->used; ++i) {
        const char *text = marker_label(record, i, label);
        if (!text) continue;
        size_t used = strlen(summary);
        snprintf(summary + used, size - used, "%s%s", used ? PLAY_MARKER_SEPARATOR : "", text);
    }
}

enum { ROW_STEP = MTG_MIN_TOUCH + MTG_SPACE_XS };

lv_obj_t *play_marker_row(lv_obj_t *list, unsigned index, int width, const char *text,
                          mtg_action_style_t style, lv_event_cb_t action, unsigned value)
{
    lv_obj_t *row = mtg_action(list, text, MTG_SPACE_XS, index * ROW_STEP, width - 2 * MTG_SPACE_XS,
                               MTG_MIN_TOUCH, style, NULL, 0);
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
    mtg_action_keep_amount_visible(row, style, name, count);
}

bool play_marker_list_fit(lv_obj_t *list, unsigned count)
{
    if (!count) {
        lv_obj_set_hidden(list, true);
        return false;
    }
    return mtg_action_list_fit(list, (int)count * ROW_STEP - MTG_SPACE_XS);
}

lv_obj_t *play_marker_list(lv_obj_t *parent, const tracker_record_t *record, int x, int y,
                      int width, int height, lv_event_cb_t choose)
{
    lv_obj_t *list = mtg_action_list(parent, x, y, width, height);
    unsigned count = 0;
    char label[PLAY_MARKER_LABEL_SIZE];
    for (unsigned i = 0; i < record->used; ++i) {
        const char *text = marker_label(record, i, label);
        if (text) play_marker_row(list, count++, width, text, MTG_ACTION_ABILITY, choose, i);
    }
    if (play_marker_list_fit(list, count)) play_gesture_enable(list);
    return list;
}
