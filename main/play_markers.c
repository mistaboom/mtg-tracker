#include "play_markers.h"
#include "play_gesture.h"
#include "ui_theme.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static uint32_t copies(const tracker_marker_t *marker)
{
    return marker->kind == MARK_NUMBERED_ABILITY ? 1 : marker->amount;
}

static void marker_label(const tracker_marker_t *marker, uint32_t count, char *label, size_t size)
{
    if (marker->kind == MARK_NUMBERED_ABILITY)
        snprintf(label, size, "%s %u", marker->name, (unsigned)marker->amount);
    else
        snprintf(label, size, "%s", marker->name);
    if (count > 1) {
        size_t used = strlen(label);
        snprintf(label + used, size - used, PLAY_MARKER_MULTIPLIER "%" PRIu32, count);
    }
}

// Keep counts by default, including consumable counters, separate triggers and
// abilities whose name alone leaves the effect ambiguous (e.g. Protection).
static bool redundant_copies(const char *name)
{
    static const char *const redundant[] = {
        "Banding", "Changeling", "Convoke", "Deathtouch", "Defender", "Delve",
        "Desertwalk", "Devoid", "Double strike", "Fear", "First strike", "Flash",
        "Flying", "Forestwalk", "Haste", "Hexproof", "Horsemanship", "Improvise",
        "Indestructible", "Infect", "Intimidate", "Islandwalk", "Legendary landwalk",
        "Lifelink", "Menace", "Mountainwalk", "Nonbasic landwalk", "Phasing",
        "Plainswalk", "Reach", "Read Ahead", "Rebound", "Shadow", "Shroud",
        "Skulk", "Split second", "Swampwalk", "Trample", "Vigilance", "Wither",
    };
    for (unsigned i = 0; i < sizeof(redundant) / sizeof(*redundant); ++i)
        if (!strcmp(name, redundant[i])) return true;
    return false;
}

static bool same_effect(const tracker_marker_t *a, const tracker_marker_t *b)
{
    if (a->kind == MARK_NUMBERED_ABILITY || b->kind == MARK_NUMBERED_ABILITY)
        return a->kind == b->kind && a->amount == b->amount && !strcmp(a->name, b->name);
    return !strcmp(a->name, b->name);
}

void play_marker_summary(const tracker_record_t *record, play_marker_view_t view,
                         char *summary, size_t size)
{
    if (!size) return;
    summary[0] = 0;
    // Keep the first occurrence in place. Combined counts can exceed one slot's
    // uint16_t limit. Each merged slot frees room for the longer label.
    uint32_t counts[TRACKER_MARKERS];
    for (unsigned i = 0; i < record->used; ++i) counts[i] = copies(&record->markers[i]);
    for (unsigned i = 0; i < record->used; ++i) {
        if (!counts[i]) continue;
        const tracker_marker_t *marker = &record->markers[i];
        if (view == PLAY_MARKERS_COLLAPSED) {
            for (unsigned j = i + 1; j < record->used; ++j) {
                if (!same_effect(marker, &record->markers[j])) continue;
                counts[i] += counts[j];
                counts[j] = 0;
            }
            if (counts[i] > 1 && redundant_copies(marker->name)) counts[i] = 1;
        }
        size_t used = strlen(summary);
        if (used) {
            snprintf(summary + used, size - used, "%s", PLAY_MARKER_SEPARATOR);
            used = strlen(summary);
        }
        marker_label(marker, counts[i], summary + used, size - used);
    }
}

void play_marker_highlight(const tracker_record_t *record, lv_obj_t *list, int source)
{
    if (!list) return;
    mtg_palette_t palette = mtg_palette();
    lv_color_t dim = lv_color_mix(palette.title, palette.focused, LV_OPA_50);
    unsigned rows = LV_MIN(record->used, lv_obj_get_child_count(list));
    for (unsigned i = 0; i < rows; ++i) {
        lv_obj_t *row = lv_obj_get_child(list, i);
        if (source < 0) {
            lv_obj_remove_local_style_prop(row, LV_STYLE_TEXT_COLOR, 0);
            lv_obj_remove_local_style_prop(row, LV_STYLE_BORDER_COLOR, 0);
        } else {
            bool match = source == (record->markers[i].kind == MARK_COUNTER);
            lv_obj_set_style_text_color(row, match ? palette.action_ink : dim, 0);
            lv_obj_set_style_border_color(row, match ? palette.accent : dim, 0);
        }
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
        const tracker_marker_t *marker = &record->markers[i];
        marker_label(marker, copies(marker), label, PLAY_MARKER_LABEL_SIZE);
        const char *text = marker->kind == MARK_COUNTER ? row : label;
        play_marker_row(list, i, width, text, MTG_ACTION_ABILITY, choose, i);
    }
    if (play_marker_list_fit(list, record->used)) play_gesture_enable(list);
    return list;
}
