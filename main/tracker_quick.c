#include "tracker_quick.h"
#include "tracker_ui.h"
#include "quick_history.h"
#include "play_markers.h"
#include "device_settings.h"
#include "board_diagnostics.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

// One local live configuration can precede the distinct group and saved rows.
// Never move a target under a finger or replace the object being confirmed.
static EXT_RAM_BSS_ATTR quick_preset_t choices[QUICK_CHOICES + 1], pending[QUICK_CHOICES + 1];
static EXT_RAM_BSS_ATTR tracker_record_t selected;
static EXT_RAM_BSS_ATTR char detail[PLAY_MARKER_SUMMARY_SIZE];
static lv_obj_t *screen, *list;
static tracker_state_t *model;
static lv_event_cb_t close_menu;
static unsigned count;
static bool was_playing;
static int scroll_y;
static enum { MENU, REPLACE, ERROR } page;

static void draw(lv_event_t *event);

static bool same(const quick_preset_t *a, const quick_preset_t *b)
{
    return a->size == b->size && !memcmp(a->data, b->data, a->size);
}

static bool refresh_choices(void)
{
    unsigned n = quick_history_choices(pending + 1);
    bool local = quick_capture(pending, &model->active);
    for (unsigned i = 1; local && i <= n; ++i) local = !same(pending, pending + i);
    const quick_preset_t *first = pending + (local ? 0 : 1);
    n += local;
    bool changed = count != n;
    for (unsigned i = 0; !changed && i < n; ++i) changed = !same(&choices[i], first + i);
    if (changed) memcpy(choices, first, n * sizeof(*choices));
    count = n;
    return changed;
}

static void commit(lv_event_t *event)
{
    const tracker_record_t *next = page == REPLACE ? &selected : NULL;
    transfer_t *t = device_transfers();
    if (!t || t->uncertain || transfer_locked(t) ||
        !quick_history_remember(&model->active, next)) {
        page = ERROR;
        draw(NULL);
        return;
    }
    if (!next) board_diagnostics_event(DIAG_CONFIRMED_RESET, 0);
    tracker_ui_replace(next);
    close_menu(event);
}

static void back(lv_event_t *event)
{
    page = MENU;
    draw(event);
}

static void show_name(lv_event_t *event)
{
    if (tracker_ui_show_name()) close_menu(event);
    else {
        page = ERROR;
        draw(NULL);
    }
}

static void choose(lv_event_t *event)
{
    unsigned i = (uintptr_t)lv_event_get_user_data(event);
    if (i >= count || !quick_restore(&selected, &choices[i])) return;
    scroll_y = lv_obj_get_scroll_y(list);
    page = REPLACE;
    const tracker_record_t *r = &model->active;
    if (r->mode == TRACK_UNNAMED && !r->quantity && !r->used && !r->base_power &&
        !r->base_toughness && !r->power_modifier && !r->toughness_modifier && was_playing)
        commit(event);
    else draw(NULL);
}

static void title(char *text, size_t size)
{
    if (selected.mode == TRACK_CREATURE)
        snprintf(text, size, "%" PRId32 "/%" PRId32 " %s",
                 selected.base_power, selected.base_toughness, selected.name);
    else snprintf(text, size, "%s", selected.name);
}

static void draw(lv_event_t *event)
{
    (void)event;
    lv_obj_clean(screen);
    list = NULL;
    char name[TRACKER_NAME_SIZE + 26];
    if (page == ERROR) {
        mtg_notice(screen, "Could not save.\nTracker unchanged.", back);
        return;
    }
    if (page == REPLACE) {
        title(name, sizeof(name));
        mtg_page_heading(screen, "Replace tracker?");
        play_marker_summary(&selected, PLAY_MARKERS_EXACT, detail, sizeof(detail));
        mtg_status_message(screen, name, detail);
        mtg_footer_action(screen, "Cancel", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, back, 0);
        lv_obj_t *apply = mtg_footer_action(screen, "Replace", MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, NULL, 0);
        mtg_separate_taps(apply);
        lv_obj_add_event_cb(apply, commit, LV_EVENT_CLICKED, NULL);
        return;
    }
    mtg_page_heading(screen, "Quick Token");
    bool hidden = tracker_ui_name_hidden();
    int bottom = mtg_action_y(screen, hidden ? 1 : 0);
    if (hidden)
        mtg_row_action(screen, "Show Name", bottom, MTG_SLOT_FULL, MTG_ACTION_PLAIN, show_name, 0);
    if (!count) {
        const char *empty = "Reset a named tracker\nto use it again here.";
        if (hidden)
            mtg_page_caption(screen, MTG_LIST_TOP, bottom - MTG_SPACE_SM - MTG_LIST_TOP, MTG_SECTION_TITLE, empty);
        else mtg_dialog_message(screen, empty);
    } else {
        list = mtg_menu_list(screen, MTG_LIST_TOP, bottom - MTG_SPACE_SM);
        for (unsigned i = 0; i < count; ++i) {
            if (!quick_restore(&selected, &choices[i])) continue;
            title(name, sizeof(name));
            play_marker_summary(&selected, PLAY_MARKERS_EXACT, detail, sizeof(detail));
            mtg_menu_value(list, name, detail, i, choose, i);
        }
        mtg_fade_scroll_edges(list);
        if (scroll_y) lv_obj_scroll_to_y(list, scroll_y, LV_ANIM_OFF);
    }
    mtg_footer_action(screen, "Cancel", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, close_menu, 0);
    mtg_footer_action(screen, "Reset", MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, commit, 0);
}

void tracker_quick_open(lv_obj_t *parent, tracker_state_t *tracker, lv_event_cb_t close)
{
    screen = parent;
    model = tracker;
    was_playing = tracker_ui_playing();
    close_menu = close;
    page = MENU;
    scroll_y = 0;
    refresh_choices();
    draw(NULL);
}

void tracker_quick_refit(void)
{
    if (list) scroll_y = lv_obj_get_scroll_y(list);
    draw(NULL);
}

void tracker_quick_refresh(bool returning)
{
    static uint32_t checked;
    if (!returning && (page != MENU || lv_tick_elaps(checked) < 300 ||
        mtg_input_pressed() || (list && lv_obj_is_scrolling(list)))) return;
    checked = lv_tick_get();
    if (!refresh_choices()) return;
    if (list) scroll_y = lv_obj_get_scroll_y(list);
    // Settings can clear the list or leave the group during confirmation.
    page = MENU;
    draw(NULL);
}
