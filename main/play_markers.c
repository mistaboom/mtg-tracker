#include "play_markers.h"
#include "board_diagnostics.h"
#include "number_picker.h"
#include "play_gesture.h"
#include "ui_theme.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

// Numbered abilities are individual instances. A plain ability and physical
// counters sharing a name use one row in the position of their earliest entry.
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
    int counter = tracker_find_marker(record, name, MARK_COUNTER);
    if (counter < 0 || record->markers[counter].amount <= 1) return name;
    snprintf(label, PLAY_MARKER_LABEL_SIZE, "%s%s%u", name, PLAY_MARKER_MULTIPLIER,
             (unsigned)record->markers[counter].amount);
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

static tracker_state_t *menu_state;
static unsigned menu_index;
static bool menu_allows_counter;
static lv_obj_t *menu_title;
static void (*close_menu)(void);

static void back(lv_event_t *event)
{
    (void)event;
    close_menu();
}

static void remove_ability(lv_event_t *event)
{
    unsigned index = (uintptr_t)lv_event_get_user_data(event);
    tracker_remove_marker(&menu_state->active, index);
    close_menu();
}

static void finish_number_edit(number_picker_result_t result, int32_t value, void *context)
{
    if (result == NUMBER_PICKER_CONFIRM) {
        tracker_set_ability_number(&menu_state->active, menu_index, (uint16_t)value);
        close_menu();
        return;
    }
    lv_obj_t *parent = context;
    lv_obj_clean(parent);
    play_keyword_menu(parent, menu_state, menu_index, false, close_menu);
}

static void edit_number(lv_event_t *event)
{
    lv_obj_t *parent = lv_obj_get_parent(lv_event_get_current_target(event));
    const tracker_marker_t *marker = &menu_state->active.markers[menu_index];
    number_picker_config_t config = {
        .title = marker->name, .confirm_label = "Save",
        .minimum = 0, .maximum = UINT16_MAX, .initial = marker->amount,
        .on_result = finish_number_edit, .context = parent
    };
    number_picker_open(parent, &config);
}

static void change_counter(lv_event_t *event)
{
    tracker_record_t *record = &menu_state->active;
    const char *name = record->markers[menu_index].name;
    int counter = tracker_find_marker(record, name, MARK_COUNTER);
    bool add = (intptr_t)lv_event_get_user_data(event) > 0;
    if (add) {
        if (!tracker_add_marker(record, name, MARK_COUNTER)) return;
    } else if (counter >= 0) {
        if (record->markers[counter].amount <= 1) tracker_remove_marker(record, (unsigned)counter);
        else --record->markers[counter].amount;
    } else {
        return;
    }
    close_menu();
}

void play_keyword_menu(lv_obj_t *parent, tracker_state_t *state, unsigned index,
                       bool allows_counter, void (*done)(void))
{
    if (index >= state->active.used) { done(); return; }
    // A credit can refresh this menu behind Settings or a reset dialog.
    if (lv_screen_active() == parent) board_diagnostics_page(DIAG_MARKER);
    menu_state = state;
    menu_index = index;
    menu_allows_counter = allows_counter;
    close_menu = done;

    const tracker_record_t *record = &state->active;
    const tracker_marker_t *marker = &record->markers[index];
    const char *name = marker->name;
    bool numbered = marker->kind == MARK_NUMBERED_ABILITY;
    int ability = numbered ? (int)index : tracker_find_marker(record, name, MARK_ABILITY);
    int counter = numbered ? -1 : tracker_find_marker(record, name, MARK_COUNTER);
    unsigned amount = counter >= 0 ? record->markers[counter].amount : 0;
    bool can_count = !numbered && (counter >= 0 || allows_counter);
    bool no_slot = counter < 0 && record->used == TRACKER_MARKERS;
    char label[PLAY_MARKER_LABEL_SIZE];
    int width = lv_obj_get_content_width(parent) - 2 * MTG_SPACE_LG;
    mtg_label_box_t title = mtg_label_box(parent, MTG_SPACE_LG, MTG_SPACE_LG, width, MTG_MIN_TOUCH, 0);
    mtg_label_box_style(&title, MTG_SECTION_TITLE, true);
    mtg_label_box_set_text(&title, numbered ? marker_label(record, index, label) : name);
    menu_title = title.label;
    lv_obj_null_on_delete(&menu_title);
    if (numbered) {
        mtg_action(parent, "Edit number", MTG_SPACE_LG, (MTG_SCREEN_SIZE - MTG_MIN_TOUCH) / 2,
                   MTG_COUNT_WIDTH, MTG_MIN_TOUCH, MTG_ACTION_PLAIN, edit_number, 0);
    } else if (ability >= 0) {
        mtg_caption(parent, "Printed ability", MTG_FONT_BODY, 52, 92, 376);
    }

    if (can_count) {
        char number[8];
        snprintf(number, sizeof(number), "%u", amount);
        mtg_label_box_t value = mtg_label_box(parent, MTG_SPACE_LG, 128, MTG_COUNT_WIDTH, 104, 0);
        mtg_label_box_style(&value, MTG_SECTION_NUMBER, true);
        mtg_label_box_set_text(&value, number);
        const char *status = record->mode == TRACK_CREATURE ? "Counters per creature" : "Counters";
        if (no_slot) status = "Marker slots full";
        if (amount == UINT16_MAX) status = "Counter limit reached";
        mtg_caption(parent, status, MTG_FONT_BODY, MTG_SPACE_LG, 232, MTG_COUNT_WIDTH);

        lv_obj_t *remove = mtg_action(parent, "Remove one", MTG_SPACE_LG, 289, MTG_PAIR_WIDTH,
                                       MTG_MIN_TOUCH, MTG_ACTION_PLAIN, change_counter, -1);
        lv_obj_t *add = mtg_action(parent, "Add one", MTG_SPACE_LG + MTG_PAIR_WIDTH + MTG_SPACE_SM,
                                    289, MTG_PAIR_WIDTH, MTG_MIN_TOUCH, MTG_ACTION_PRIMARY, change_counter, 1);
        if (counter < 0) mtg_button_disable(remove);
        if (no_slot || amount == UINT16_MAX) mtg_button_disable(add);
    }
    int footer_y = mtg_footer_y(lv_obj_get_content_height(parent), MTG_MIN_TOUCH);
    if (ability >= 0) {
        mtg_action(parent, "Back", MTG_SPACE_LG, footer_y, MTG_PAIR_WIDTH, MTG_MIN_TOUCH,
                   MTG_ACTION_ACCENT_TEXT, back, 0);
        mtg_action(parent, "Remove ability", MTG_SPACE_LG + MTG_PAIR_WIDTH + MTG_SPACE_SM,
                   footer_y, MTG_PAIR_WIDTH, MTG_MIN_TOUCH, MTG_ACTION_PLAIN, remove_ability, ability);
    } else {
        mtg_action(parent, "Back", 138, footer_y, 204, MTG_MIN_TOUCH, MTG_ACTION_ACCENT_TEXT, back, 0);
    }
    lv_obj_update_layout(parent);
}

void play_keyword_refresh(lv_obj_t *parent)
{
    // Credits can append counters or fill the last free slot. Existing marker
    // indices stay stable. Opening a number draft deletes the menu title.
    if (!menu_title || lv_obj_get_parent(menu_title) != parent) return;
    lv_obj_clean(parent);
    play_keyword_menu(parent, menu_state, menu_index, menu_allows_counter, close_menu);
}
