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

// Freeze the choices for the duration of a visit. Incoming edits must never
// replace a row under a finger or change the object behind a confirmation.
static EXT_RAM_BSS_ATTR quick_preset_t choices[QUICK_CHOICES];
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
        play_marker_summary(&selected, detail, sizeof(detail));
        mtg_status_message(screen, name, detail);
        mtg_footer_action(screen, "Cancel", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, back, 0);
        lv_obj_t *apply = mtg_footer_action(screen, "Replace", MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, commit, 0);
        mtg_separate_taps(apply);
        return;
    }
    mtg_page_heading(screen, "Quick actions");
    if (!count) {
        mtg_dialog_message(screen, "Reset a named tracker\nto use it again here.");
    } else {
        list = mtg_menu_list(screen, MTG_LIST_TOP, mtg_action_y(screen, 0) - MTG_SPACE_SM);
        int width = lv_obj_get_style_width(list, 0) - MTG_LIST_GUTTER;
        for (unsigned i = 0; i < count; ++i) {
            if (!quick_restore(&selected, &choices[i])) continue;
            title(name, sizeof(name));
            play_marker_summary(&selected, detail, sizeof(detail));
            if (*detail)
                mtg_value_row(list, name, detail, 0, i * MTG_MENU_STEP, width,
                              MTG_MENU_ROW_HEIGHT, false, choose, i);
            else mtg_menu_action(list, name, i, choose, i);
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
    count = quick_history_choices(choices);
    draw(NULL);
}

void tracker_quick_refit(void)
{
    if (list) scroll_y = lv_obj_get_scroll_y(list);
    draw(NULL);
}
