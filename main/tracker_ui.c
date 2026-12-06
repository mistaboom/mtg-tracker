#include "tracker_ui.h"
#include "board_diagnostics.h"
#include "device_settings.h"
#include "keyboard_ui.h"
#include "number_picker.h"
#include "page_slide.h"
#include "play_gesture.h"
#include "play_markers.h"
#include "section_stack.h"
#include "ui_theme.h"
#include <inttypes.h>
#include <stdio.h>

typedef enum { SECTION_QUANTITY, SECTION_ABILITIES, SECTION_STATS, SECTION_COUNT } tracker_section_t;

static tracker_state_t *state;
static lv_obj_t *screen;
static tracker_section_t focused;
static enum { PLAY_VIEW, SEARCH_VIEW, STATS_VIEW, NUMBER_VIEW, ERROR_VIEW } view_kind;
static mtg_label_box_t error_message;
static lv_obj_t *marker_list;
static mtg_titled_value_t quantity_boxes;
static struct {
    bool counters;
    int32_t power, toughness, saved_power, saved_toughness;
    number_editor_t editor;
} stats_editor;
static mtg_label_box_t stat_total;

static void play(void);

bool tracker_ui_playing(void)
{
    return view_kind == PLAY_VIEW && lv_screen_active() == screen;
}

static void dismiss_save_error(lv_event_t *event)
{
    (void)event;
    play();
}

static void save_error(void)
{
    play_gesture_cancel();
    lv_obj_clean(screen);
    transfer_t *t = device_transfers();
    const char *message = !t || t->uncertain ? "Storage uncertain. Restart to check."
                                             : "Could not save this change";
    view_kind = ERROR_VIEW;
    error_message = mtg_notice(screen, message, dismiss_save_error);
}

// Device storage restores the previous model on failure. Discard editors
// referencing the attempted change, and tell the player to retry it.
static bool persist(bool new_object)
{
    if (device_tracker_save(new_object)) return true;
    save_error();
    return false;
}

bool tracker_ui_name_hidden(void)
{
    return device_tracker_name_hidden();
}

void tracker_ui_hide_name(void)
{
    if (device_tracker_set_name_hidden(true)) play();
    else save_error();
}

bool tracker_ui_show_name(void)
{
    if (!device_tracker_set_name_hidden(false)) return false;
    // Quick Token can cover a draft. Let that editor finish before redrawing.
    if (view_kind == PLAY_VIEW) tracker_ui_refresh();
    return true;
}

static void finish_edit(void)
{
    if (persist(false)) play();
}

static mtg_label_box_t text_box(const section_view_t *view, int right, int top, int bottom,
                                mtg_text_role_t role)
{
    // Reserve matching space on both sides so a trailing action never moves
    // the center of the section's text.
    int inset = LV_MAX(mtg_action_inset(view->width), view->width - right);
    return mtg_label_box(view->panel, inset, top, view->width - 2 * inset, bottom - top,
                         role, view->expanded);
}

static bool show_section_value(tracker_section_t section, bool has_value)
{
    return focused == section || has_value;
}

static void refresh_quantity(bool draw_title)
{
    const tracker_record_t *r = &state->active;
    char number[16] = "";
    bool show_count = r->mode == TRACK_CREATURE ? r->quantity > 1 : r->quantity != 0;
    if (show_section_value(SECTION_QUANTITY, show_count)) {
        const char *prefix = focused == SECTION_QUANTITY ? "" : "×";
        snprintf(number, sizeof(number), "%s%" PRId32, prefix, r->quantity);
    }
    if (draw_title) mtg_titled_value_set_text(&quantity_boxes, r->name[0] ? r->name : "Name", number);
    else mtg_label_box_set_text(&quantity_boxes.value, number);
}

static bool has_stats(const tracker_record_t *r)
{
    return r->base_power || r->base_toughness || r->power_modifier || r->toughness_modifier;
}

static void format_pair(char *text, size_t size, int64_t power, int64_t toughness, bool counters)
{
    snprintf(text, size, counters ? "%+" PRId64 "/%+" PRId64 : "%" PRId64 "/%" PRId64,
             power, toughness);
}

static void show_pair(const mtg_label_box_t *box, int64_t power, int64_t toughness, bool counters)
{
    char text[32];
    format_pair(text, sizeof(text), power, toughness, counters);
    mtg_label_box_set_text(box, text);
}

static void refresh_stats(void)
{
    const tracker_record_t *r = &state->active;
    if (focused != SECTION_STATS && !has_stats(r)) {
        mtg_label_box_set_text(&stat_total, "Power / Toughness");
        return;
    }
    show_pair(&stat_total, tracker_total_power(r), tracker_total_toughness(r), false);
}

static void preview_stats(bool counter, char *text, size_t size)
{
    const tracker_record_t *r = &state->active;
    format_pair(text, size, counter ? r->power_modifier : r->base_power,
                counter ? r->toughness_modifier : r->base_toughness, counter);
}

static void refresh_stats_editor(void)
{
    show_pair(&stats_editor.editor.number, stats_editor.power, stats_editor.toughness, stats_editor.counters);
    bool dirty = stats_editor.power != stats_editor.saved_power ||
                 stats_editor.toughness != stats_editor.saved_toughness;
    mtg_edit_actions_update(stats_editor.editor.leave, stats_editor.editor.confirm, dirty);
}

static int32_t rebase_counter(int32_t draft, int32_t saved, int32_t current)
{
    int64_t next = (int64_t)draft + current - saved;
    return (int32_t)LV_CLAMP(INT32_MIN, next, INT32_MAX);
}

// A transfer can land while the counter editor is covered by another screen.
// Keep the local adjustment relative to the new balance. Cancel leaves the credit intact.
static void rebase_stats_editor(void)
{
    const tracker_record_t *r = &state->active;
    if (stats_editor.saved_power == r->power_modifier && stats_editor.saved_toughness == r->toughness_modifier)
        return;
    stats_editor.power = rebase_counter(stats_editor.power, stats_editor.saved_power, r->power_modifier);
    stats_editor.toughness = rebase_counter(stats_editor.toughness, stats_editor.saved_toughness, r->toughness_modifier);
    stats_editor.saved_power = r->power_modifier;
    stats_editor.saved_toughness = r->toughness_modifier;
    refresh_stats_editor();
}

static void adjust(play_gesture_action_t action, int delta)
{
    // Updating labels in place keeps a hold active even when the pair crosses zero.
    if (action == PLAY_ADJUST_COUNT) {
        // The expanded count always has a value. Its title keeps the same bounds.
        if (tracker_adjust(state, delta) && persist(false)) refresh_quantity(false);
    } else {
        int power = action == PLAY_ADJUST_TOUGHNESS ? 0 : delta;
        int toughness = action == PLAY_ADJUST_POWER ? 0 : delta;
        if (view_kind == STATS_VIEW) {
            if (tracker_shift_pair(&stats_editor.power, &stats_editor.toughness, power, toughness))
                refresh_stats_editor();
        } else if (tracker_shift_stats(&state->active, power, toughness) && persist(false)) {
            section_flag_close();
            refresh_stats();
        }
    }
}

static const char marker_limit[] = "Marker limit reached";

static void finish_ability_number(number_picker_result_t result, int32_t value, void *context)
{
    view_kind = SEARCH_VIEW;
    if (result == NUMBER_PICKER_CANCEL) {
        keyboard_draw();
        return;
    }
    const vocabulary_t *entry = context;
    bool added = result == NUMBER_PICKER_ALTERNATE
               ? tracker_add_marker(&state->active, entry->name, MARK_ABILITY)
               : tracker_add_numbered_ability(&state->active, entry->name, (uint16_t)value);
    if (added) finish_edit();
    else keyboard_show_error(marker_limit);
}

static const char *apply_entry(const vocabulary_t *entry, unsigned action)
{
    const char *name = entry->name;
    if (action == VOC_ABILITY && (entry->actions & VOC_ABILITY_NUMBER)) {
        number_picker_config_t picker = {
            .title = name, .confirm_label = "Add", .minimum = 1, .maximum = UINT16_MAX, .initial = 1,
            .alternate_label = entry->actions & VOC_ABILITY_OPTIONAL_NUMBER ? "No number" : NULL,
            .on_result = finish_ability_number, .context = (void *)entry
        };
        if (!number_picker_open(screen, &picker)) return "Unable to open number picker";
        view_kind = NUMBER_VIEW;
        return NULL;
    }
    switch (action) {
    case VOC_CREATURE:
        if (state->active.mode == TRACK_CREATURE) {
            // A rename preserves this creature's quantities, markers and stats.
            // The transfer service changes the object ID if the name changes.
            snprintf(state->active.name, sizeof(state->active.name), "%s", name);
            finish_edit();
            return NULL;
        }
        // fall through
    case VOC_QUANTITY:
        if (!tracker_confirm_name(&state->active, name,
                                  action == VOC_CREATURE ? TRACK_CREATURE : TRACK_NONCREATURE))
            return "Name already set";
        break;
    case VOC_ABILITY:
    case VOC_COUNTER:
        if (!tracker_add_marker(&state->active, name, action == VOC_ABILITY ? MARK_ABILITY : MARK_COUNTER)) {
            if (action == VOC_COUNTER && tracker_find_marker(&state->active, name, MARK_COUNTER) >= 0)
                return "Counter limit reached";
            return marker_limit;
        }
        break;
    default:
        return "Unknown entry";
    }
    if (persist(action == VOC_CREATURE || action == VOC_QUANTITY)) play();
    return NULL;
}

static void search(const char *title, keyboard_pool_t pool, tracker_section_t section)
{
    focused = section;
    play_gesture_cancel();
    view_kind = SEARCH_VIEW;
    keyboard_open_with_none(screen, title, pool, apply_entry, play,
                            section == SECTION_QUANTITY ? tracker_ui_hide_name : NULL);
}

static unsigned creature_name(const vocabulary_t *entry)
{
    return entry->actions & VOC_CREATURE;
}

static void choose_name(lv_event_t *event)
{
    (void)event;
    keyboard_pool_t pool = keyboard_names();
    if (state->active.mode == TRACK_CREATURE) pool.actions_for = creature_name;
    search("Choose name", pool, SECTION_QUANTITY);
}

static void add_ability(lv_event_t *event)
{
    (void)event;
    search("Add ability", keyboard_abilities(state->active.mode == TRACK_CREATURE), SECTION_ABILITIES);
}

static void add_counter(lv_event_t *event)
{
    (void)event;
    search("Add counter", keyboard_counters(), SECTION_ABILITIES);
}

static void finish_stats_edit(lv_event_t *event)
{
    if ((uintptr_t)lv_event_get_user_data(event) != NUMBER_PICKER_CONFIRM) {
        play();
        return;
    }
    if (stats_editor.counters) {
        rebase_stats_editor();
        state->active.power_modifier = stats_editor.power;
        state->active.toughness_modifier = stats_editor.toughness;
    } else {
        tracker_set_base_stats(&state->active, stats_editor.power, stats_editor.toughness);
    }
    finish_edit();
}

static void edit_stats(bool counters)
{
    play_gesture_cancel();
    view_kind = STATS_VIEW;
    board_diagnostics_page(counters ? DIAG_NUMBER : DIAG_BASE);
    focused = SECTION_STATS;
    const tracker_record_t *r = &state->active;
    stats_editor.counters = counters;
    stats_editor.saved_power = stats_editor.power = counters ? r->power_modifier : r->base_power;
    stats_editor.saved_toughness = stats_editor.toughness = counters ? r->toughness_modifier : r->base_toughness;
    lv_obj_clean(screen);

    lv_obj_t *body = number_editor_create(screen, counters ? "Stat counters" : "Base stats", "Save",
                                          finish_stats_edit, &stats_editor.editor);
    if (!body) {
        play();
        return;
    }
    play_gesture_attach(body, PLAY_GESTURE_STAT_EDITOR, adjust);
    refresh_stats_editor();
    // Another touch sample can arrive before LVGL's next display refresh.
    lv_obj_update_layout(screen);
}

static void edit_base_stats(lv_event_t *event)
{
    (void)event;
    edit_stats(false);
}

static void edit_stat_counters(lv_event_t *event)
{
    (void)event;
    edit_stats(true);
}

static struct {
    lv_obj_t *page;
    unsigned index;
} marker_editor;

static void finish_marker(number_picker_result_t result, int32_t value, void *context)
{
    (void)context;
    if (result == NUMBER_PICKER_CANCEL) {
        play();
        return;
    }
    tracker_record_t *r = &state->active;
    unsigned index = marker_editor.index;
    if (index >= r->used) {
        play();
        return;
    }
    uint8_t kind = r->markers[index].kind;
    if (result == NUMBER_PICKER_RECLASSIFY)
        kind = kind == MARK_COUNTER ? MARK_ABILITY : MARK_COUNTER;
    if (tracker_edit_marker(r, index, value, kind)) finish_edit();
    else {
        lv_obj_clean(screen);
        view_kind = ERROR_VIEW;
        error_message = mtg_notice(screen, "Too many copies to combine", dismiss_save_error);
    }
}

static void choose_marker(lv_event_t *event)
{
    unsigned index = (uintptr_t)lv_event_get_user_data(event);
    const tracker_record_t *r = &state->active;
    if (index >= r->used) return;
    const tracker_marker_t *marker = &r->markers[index];
    bool counter = marker->kind == MARK_COUNTER;
    keyboard_pool_t other = counter ? keyboard_abilities(r->mode == TRACK_CREATURE) : keyboard_counters();
    number_picker_config_t picker = {
        .title = marker->name, .edit_marker = true, .marker_is_counter = counter,
        .can_reclassify = marker->kind != MARK_NUMBERED_ABILITY && keyboard_actions_for_name(other, marker->name),
        .minimum = 0, .maximum = UINT16_MAX, .initial = marker->amount, .on_result = finish_marker
    };
    if (!number_picker_open(screen, &picker)) return;
    view_kind = NUMBER_VIEW;
    marker_editor.index = index;
    marker_editor.page = lv_obj_get_child(screen, 0);
    lv_obj_null_on_delete(&marker_editor.page);
    board_diagnostics_page(DIAG_MARKER);
}

static void expand_section(lv_event_t *event)
{
    focused = (tracker_section_t)(uintptr_t)lv_event_get_user_data(event);
    play();
}

static void draw_quantity(const section_view_t *view)
{
    bool unnamed = state->active.mode == TRACK_UNNAMED;
    if (unnamed && focused == SECTION_STATS) play_gesture_swipe_up_into(view->panel, tracker_ui_hide_name);
    static const section_action_t blank = {.tap = choose_name, .hide = tracker_ui_hide_name};
    static const section_action_t rename = {.tap = choose_name};
    bool editable = unnamed || (view->expanded && state->active.mode == TRACK_CREATURE);
    int right = editable ? section_edit_button(view, unnamed ? &blank : &rename)
                         : view->width - mtg_action_inset(view->width);
    int height = view->bottom - view->top;
    int name_height = view->expanded ? LV_MIN(height / 3, MTG_FONT_VALUE->line_height) : height / 2;
    int split = view->top + name_height;
    quantity_boxes.title = text_box(view, right, view->top, split, unnamed ? MTG_SECTION_TITLE : MTG_SECTION_NAME);
    quantity_boxes.value = text_box(view, right, split, view->bottom, MTG_SECTION_NUMBER);
    refresh_quantity(true);
    if (view->expanded) play_gesture_attach(view->panel, PLAY_GESTURE_COUNT, adjust);
}

static void preview_abilities(int source)
{
    play_marker_highlight(&state->active, marker_list, source);
}

static void draw_abilities(const section_view_t *view)
{
    const tracker_record_t *record = &state->active;
    static const section_action_t actions[] = {
        {.tap = add_ability, .highlight = preview_abilities},
        {.tap = add_counter, .highlight = preview_abilities, .counter = true}
    };
    int right = section_base_controls(view, actions);
    if (view->expanded) {
        int inset = mtg_action_inset(view->width);
        int width = right - inset, height = view->bottom - view->top;
        if (record->used) {
            marker_list = play_marker_list(view->panel, record, inset, view->top, width, height, choose_marker);
            lv_obj_null_on_delete(&marker_list);
        } else {
            mtg_role_box(view->panel, "Abilities", inset, view->top, width, height, MTG_SECTION_TITLE, true);
        }
        play_gesture_on(view->panel, PLAY_INPUT_TAP, add_counter, (intptr_t)view->index);
    } else {
        // The label copies the text. Keep the full roster off the UI task stack.
        static char summary[PLAY_MARKER_SUMMARY_SIZE];
        play_marker_summary(record, PLAY_MARKERS_COLLAPSED, summary, sizeof(summary));
        mtg_label_box_t box = text_box(view, right, view->top, view->bottom,
                                       summary[0] ? MTG_SECTION_SUMMARY : MTG_SECTION_TITLE);
        mtg_label_box_set_text(&box, summary[0] ? summary : "Abilities");
    }
}

static void draw_stats(const section_view_t *view)
{
    static const section_action_t actions[] = {
        {.tap = edit_base_stats, .value = preview_stats},
        {.tap = edit_stat_counters, .value = preview_stats, .counter = true}
    };
    int right = section_base_controls(view, actions);
    if (view->expanded) {
        // Only the two circular buttons reserve space for the lifetime of this panel.
        int left = MTG_SECTION_EDGE / 2;
        stat_total = mtg_label_box(view->panel, left, view->top, right - left, view->bottom - view->top,
                                   tracker_ui_name_hidden() ? MTG_PAPER_STATS : MTG_SECTION_NUMBER, true);
        // Split vertical swipes at the displayed pair. The whole panel still accepts taps and holds.
        play_gesture_attach_stats(view->panel, left + (right - left) / 2, adjust);
    } else {
        stat_total = text_box(view, right, view->top, view->bottom,
                              has_stats(&state->active) ? MTG_SECTION_NUMBER : MTG_SECTION_TITLE);
    }
    refresh_stats();
}

static void play(void)
{
    board_diagnostics_page(DIAG_PLAY);
    play_gesture_cancel();
    tracker_ui_refresh();
}

// Also used while Transfers is active. Updating the inactive screen must
// leave the current gesture and diagnostic page alone.
void tracker_ui_refresh(void)
{
    page_slide_invalidate_page(screen);
    view_kind = PLAY_VIEW;
    bool creature_sections = tracker_has_creature_sections(&state->active);
    bool hidden = tracker_ui_name_hidden();
    if (hidden && focused == SECTION_QUANTITY) focused = SECTION_STATS;
    const section_item_t sections[SECTION_COUNT] = {
        [SECTION_QUANTITY] = {!hidden, draw_quantity},
        [SECTION_ABILITIES] = {creature_sections, draw_abilities},
        [SECTION_STATS] = {creature_sections, draw_stats}
    };
    lv_obj_clean(screen);
    section_stack_draw(screen, sections, SECTION_COUNT, focused, expand_section);
}

static void refresh_play_in_place(void)
{
    int y = marker_list ? lv_obj_get_scroll_y(marker_list) : 0;
    tracker_ui_refresh();
    if (marker_list) lv_obj_scroll_to_y(marker_list, y, LV_ANIM_OFF);
}

// A credit can arrive while a keyboard, number picker or stat edit is open.
// Those editors apply their draft to the live record when the player finishes.
void tracker_ui_balance_changed(void)
{
    if (view_kind != PLAY_VIEW) {
        if (view_kind == STATS_VIEW && stats_editor.counters) rebase_stats_editor();
        if (marker_editor.page) {
            int32_t value = tracker_marker_value(&state->active, marker_editor.index);
            number_picker_rebase_marker(screen, UINT16_MAX, value);
        }
        return;
    }
    refresh_play_in_place();
}

void tracker_ui_refit(void)
{
    // Settings can cover any editor. Preserve its draft and navigation state.
    switch (view_kind) {
    case PLAY_VIEW: refresh_play_in_place(); break;
    case SEARCH_VIEW: keyboard_refit(); break;
    case STATS_VIEW: number_editor_refit(&stats_editor.editor); break;
    case NUMBER_VIEW: number_picker_refit(screen); break;
    case ERROR_VIEW:
        mtg_label_box_refit(&error_message);
        mtg_refit_actions(screen);
        break;
    }
}

void tracker_ui_reset(void) { tracker_ui_replace(NULL); }

void tracker_ui_replace(const tracker_record_t *next)
{
    if (transfer_locked(device_transfers())) return;
    if (next) state->active = *next;
    else tracker_reset(state);
    focused = SECTION_QUANTITY;
    if (persist(true)) play();
}

static void leave_tracker(lv_event_t *event)
{
    (void)event;
    section_flag_close();
}

lv_obj_t *tracker_ui_create(tracker_state_t *model)
{
    state = model;
    focused = SECTION_QUANTITY;
    screen = mtg_screen_create();
    lv_obj_add_event_cb(screen, leave_tracker, LV_EVENT_SCREEN_UNLOAD_START, NULL);
    play();
    return screen;
}
