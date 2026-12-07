#include "power_page.h"
#include "device_power.h"
#include "device_settings.h"
#include "play_gesture.h"
#include "ui_theme.h"
#include <stdio.h>

typedef enum { EDIT, ASK, LOCAL_STOP, DELIVERY, EDIT_ERROR, RADIO_ERROR } view_t;
enum { LOCAL_STOP_NOTICE_MS = 200 };

static struct {
    lv_obj_t *screen;
    void (*redraw)(void), (*back)(void), (*settings)(void);
    device_settings_draft_t draft;
    device_power_status_t shown;
    group_pref_t revision;
    uint32_t membership, stop_started;
    view_t view;
    const char *notice;
    bool painted, direct, enabling;
} page;

static uint8_t value(uint16_t id)
{
    return device_draft_value(&page.draft, id);
}

uint8_t power_page_theme(void)
{
    return value(PREF_THEME);
}

bool power_page_brightness_preview(void)
{
    // Keep holding a dirty value even if a peer happens to match it, then
    // changes again. Cancel restores the latest commit, never the opening one.
    for (size_t i = 0; i < page.draft.count; ++i)
        if (page.draft.edits[i].id == PREF_BRIGHTNESS) return true;
    return false;
}

void power_page_enter(void (*redraw)(void), void (*back)(void), void (*settings)(void), bool delivery)
{
    page.draft.count = 0;
    page.direct = delivery;
    page.enabling = false;
    page.view = delivery ? DELIVERY : EDIT;
    page.notice = NULL;
    page.redraw = redraw;
    page.back = back;
    page.settings = settings;
}

// A local stop normally takes a few service ticks, including the updater's
// acknowledgement. Delay only the automatic status page. A tap on the row
// can still open it immediately, and group decisions and errors never wait.
static view_t current_view(device_power_status_t v)
{
    bool local = !v.incoming && !v.sender;
    if (local && v.phase == POWER_COMPLETE && (page.view == DELIVERY || page.view == LOCAL_STOP))
        return EDIT;
    if (page.view != LOCAL_STOP) return page.view;
    bool settling = v.phase == POWER_STOPPING || (v.phase == POWER_WAITING && v.wait == POWER_UPDATE);
    if (local && settling && lv_tick_elaps(page.stop_started) < LOCAL_STOP_NOTICE_MS) return LOCAL_STOP;
    return DELIVERY;
}

bool power_page_changed(void)
{
    device_power_status_t v = device_power_status(), old = page.shown;
    return current_view(v) != page.view || v.phase != old.phase || v.wait != old.wait ||
           v.incoming != old.incoming ||
           v.known != old.known || v.confirmed != old.confirmed ||
           v.busy != old.busy || v.sender != old.sender || v.deferred != old.deferred;
}

static void show(view_t view, const char *notice)
{
    if (view == EDIT) page.direct = false;
    page.view = view;
    page.notice = notice;
    page.redraw();
}

static void edit(lv_event_t *event)
{
    (void)event;
    show(EDIT, NULL);
}

// Automatic review from play has no editor beneath it. An explicit review
// inside Power must return to the existing draft and its previews.
static void dismiss(lv_event_t *event)
{
    if (page.direct) page.back();
    else edit(event);
}

static void discard(lv_event_t *event)
{
    (void)event;
    uint8_t saved = device_settings_get().brightness;
    if (value(PREF_BRIGHTNESS) != saved && !device_settings_apply_brightness(saved)) {
        show(EDIT_ERROR, "Could not restore brightness");
        return;
    }
    page.draft.count = 0;
    page.back();
}

static void completed(lv_event_t *event)
{
    // A review opened from play or over unsaved edits still owns its caller.
    device_power_status_t v = device_power_status();
    if (!page.direct && !page.draft.count && v.phase == POWER_COMPLETE &&
        v.sender && v.known && v.known == v.confirmed)
        page.settings();
    else dismiss(event);
}

static bool pending(void)
{
    return page.shown.phase != POWER_IDLE && page.shown.phase != POWER_COMPLETE;
}

static void review_delivery(lv_event_t *event)
{
    (void)event;
    // Tapping a staged Keep on again returns to the saved shutdown.
    // Leave other draft choices and the running delivery untouched.
    if (value(PREF_RADIO) && !device_settings_get().radio)
        device_draft_set(&page.draft, PREF_RADIO, 0);
    show(DELIVERY, NULL);
}

static void toggle(lv_event_t *event)
{
    if (page.enabling) return;
    // A peer can save during the press. Honor the step shown at press time,
    // then compare it with the newest commit when deciding if it is dirty.
    uintptr_t choice = (uintptr_t)lv_event_get_user_data(event);
    uint16_t id = choice >> 8;
    uint8_t next = (uint8_t)choice;
    if (id == PREF_BRIGHTNESS && !device_settings_apply_brightness(next)) {
        show(EDIT_ERROR, "Could not set brightness");
        return;
    }
    device_draft_set(&page.draft, id, next);
    show(EDIT, NULL);
}

static bool same_radio(void)
{
    const tracker_group_t *g = device_group();
    return g->membership == page.membership && group_radio_matches(g, &page.revision);
}

static void save(lv_event_t *event)
{
    if (page.enabling) return;
    // A peer may have committed the same selections while Save was held.
    // Leave the editor open and let refresh show the new clean state.
    if ((page.view == EDIT || page.view == LOCAL_STOP) && !device_draft_dirty(&page.draft)) return;
    // A failed boot read shows standalone defaults. Recover membership
    // before deciding whether the radio edit needs the sharing question.
    if (page.draft.count && !device_settings_ready_to_write()) {
        show(EDIT_ERROR, "Could not load settings. Try again.");
        return;
    }
    const tracker_group_t *g = device_group();
    bool was = device_settings_get().radio, want = value(PREF_RADIO);
    bool shutting_down = was && !want;
    if (page.view == ASK && (!same_radio() || !shutting_down || !g->saved.id)) {
        show(EDIT_ERROR, "Wireless changed. Review and Save.");
        return;
    }
    if (page.view == EDIT && shutting_down && g->saved.id) {
        page.membership = g->membership;
        page.revision = *group_revision(g, PREF_RADIO);
        show(ASK, NULL);
        return;
    }
    bool local = page.view == ASK && (uintptr_t)lv_event_get_user_data(event);
    if (page.draft.count && !device_draft_save(&page.draft, local)) {
        show(EDIT_ERROR, g->saved.joining ? "Waiting for group settings" : "Could not save. Try again.");
        return;
    }
    if (shutting_down) {
        page.stop_started = lv_tick_get();
        show(local || !g->saved.id ? LOCAL_STOP : DELIVERY, NULL);
    } else if (!was && want) {
        page.enabling = true;
        show(EDIT, NULL);
    } else if (!want && g->saved.radio_pending && !g->saved.delivery.deferred)
        show(DELIVERY, NULL);
    else page.back();
}

// The status at Save still describes the stopped radio. Leave the editor
// in place until the service has run and any driver handover has finished.
// An idle standalone tracker needs neither a running driver nor a router.
bool power_page_finish_enable(void)
{
    if (!page.enabling && page.view != RADIO_ERROR) return false;
    if (mtg_input_pressed() || device_group_radio_transitioning()) return false;
    page.enabling = false;
    if (!device_settings_get().radio) show(DELIVERY, NULL);
    else if (device_group_radio_ok()) {
        page.back();
        return true;
    } else if (page.view != RADIO_ERROR) show(RADIO_ERROR, NULL);
    return false;
}

static void keep_on(lv_event_t *event)
{
    (void)event;
    device_draft_set(&page.draft, PREF_RADIO, 1);
    show(EDIT, NULL);
}

enum { RETRY, FINISH, LATER };

static void delivery_choice(lv_event_t *event)
{
    // A newer operation can arrive while an older button is held down.
    if (!same_radio() || power_page_changed()) { show(DELIVERY, NULL); return; }
    switch ((uintptr_t)lv_event_get_user_data(event)) {
    case RETRY:
        show(DELIVERY, device_power_retry() ? NULL : "Could not retry yet.");
        break;
    case FINISH:
        show(DELIVERY, device_power_finish() ? NULL : "Could not finish yet.");
        break;
    case LATER:
        if (device_power_later()) show(EDIT, NULL);
        else show(DELIVERY, "Could not save. Try again.");
        break;
    }
}

static lv_obj_t *action(const char *name, unsigned above, mtg_action_slot_t slot, bool primary,
                        lv_event_cb_t cb, intptr_t arg)
{
    int y = mtg_action_y(page.screen, above);
    lv_obj_t *button = mtg_row_action(page.screen, name, y, slot,
        primary ? MTG_ACTION_PRIMARY : MTG_ACTION_PLAIN, NULL, 0);
    mtg_guard_until_drawn(button, &page.painted);
    mtg_separate_taps(button);
    play_gesture_on_button(button, cb, arg);
    return button;
}

static void small(int top, int height, const char *text)
{
    mtg_page_caption(page.screen, top, height, MTG_NOTE, text);
}

static void row(lv_obj_t *list, uint16_t id, const char *name, const char *state,
                const char *detail, bool selected, uint8_t next)
{
    int y = lv_obj_get_child_count(list) * MTG_ROW_STEP;
    char title[64];
    snprintf(title, sizeof title, "%s  %s", name, state);
    // Potential savings stay visible even when the saving choice is off.
    static const uint8_t bolts[] = {
        [PREF_RADIO] = 3, [PREF_MOTION] = 1, [PREF_BRIGHTNESS] = 3, [PREF_THEME] = 1, [PREF_TIMEOUT] = 2,
    };
    lv_obj_t *button = mtg_rated_value_row(list, title, detail, 0, y, MTG_COUNT_WIDTH,
                                          MTG_ACTION_HEIGHT, selected, bolts[id]);
    if (id == PREF_RADIO && pending())
        play_gesture_on_button(button, review_delivery, 0);
    else play_gesture_on_button(button, toggle, ((intptr_t)id << 8) | next);
}

static lv_obj_t *editor(void)
{
    const group_saved_t *saved = &device_group()->saved;
    bool review = pending() && !value(PREF_RADIO);
    bool radio = review && page.view != LOCAL_STOP ? device_wireless_enabled() : value(PREF_RADIO);
    bool motion = value(PREF_MOTION);
    uint8_t level = value(PREF_BRIGHTNESS), timeout = value(PREF_TIMEOUT);
    bool eco = level <= DEVICE_ECO_MAX;
    mtg_page_heading(page.screen, "Power");
    // Keep both actions fixed even if larger rows or gaps require scrolling.
    lv_obj_t *list = mtg_menu_list(page.screen, MTG_PAGE_TITLE_BOTTOM, mtg_action_y(page.screen, 0) - MTG_ROW_GAP);
    const char *hint = page.enabling ? "Starting wireless..." :
                       page.view == LOCAL_STOP ? "Turning wireless off..." :
                       review ? "Tap for shutdown options" :
                       pending() ? "Save to keep wireless on" :
                       radio && !device_settings_get().radio ? "Save to turn wireless on" :
                       !device_settings_get().radio ? (saved->id ? "On resumes your group" : "On restores wireless") :
                       radio ? "Wi-Fi, group play and updates" : "Pauses all wireless activity";
    row(list, PREF_RADIO, "Wireless radio", radio ? "On" : "Off", hint, !radio, !radio);
    row(list, PREF_MOTION, "Motion dice", motion ? "On" : "Off", "Tap to roll dice only.", !motion, !motion);
    char state[16], detail[64];
    snprintf(state, sizeof state, "%u%%", level);
    snprintf(detail, sizeof detail, eco ? "Off restores %u%%" : "Using %u%%",
             eco ? pref_restore_brightness(saved->restore_brightness) : level);
    row(list, PREF_BRIGHTNESS, "Eco brightness", eco ? state : "Off", detail, eco,
        pref_next_brightness(level, saved->restore_brightness));
    uint8_t theme = power_page_theme();
    bool black = theme == MTG_THEME_BLACKOUT_LOTUS;
    uint8_t next_theme = pref_next_theme(theme, group_restore_theme(device_group()));
    snprintf(detail, sizeof detail, black ? "Off restores %s" : "Using %s",
             mtg_theme_name(black ? next_theme : theme));
    row(list, PREF_THEME, mtg_theme_name(MTG_THEME_BLACKOUT_LOTUS), black ? "On" : "Off",
        detail, black, next_theme);
    snprintf(state, sizeof state, "%u min", timeout);
    row(list, PREF_TIMEOUT, "Screen timeout", timeout ? state : "None", "Hide idle play. Tap to wake.", timeout,
        pref_next_timeout(timeout));
    mtg_action_list_fit(list, lv_obj_get_child_count(list) * MTG_ROW_STEP - MTG_ROW_GAP);
    lv_obj_t *leave = action("Back", 0, MTG_SLOT_LEFT, false, discard, 0);
    lv_obj_t *commit = action("Save", 0, MTG_SLOT_RIGHT, true, save, 0);
    mtg_edit_actions_update(leave, commit, device_draft_dirty(&page.draft));
    return list;
}

static void question(void)
{
    mtg_page_heading(page.screen, "Wireless radio");
    int top = MTG_PAGE_TITLE_BOTTOM;
    mtg_page_caption(page.screen, top, MTG_STATUS_HEIGHT + MTG_CAPTION_HEIGHT, MTG_HEADING,
                     "Share this setting with the\ngroup before turning off\nwireless?");
    small(top + MTG_STATUS_HEIGHT + MTG_CAPTION_HEIGHT, MTG_STATUS_HEIGHT,
          "Membership stays saved. Enable wireless\nand tap Save on each tracker to return.");
    action("Share and turn off", 2, MTG_SLOT_FULL, true, save, 0);
    action("This tracker only", 1, MTG_SLOT_FULL, false, save, 1);
    action("Cancel", 0, MTG_SLOT_FULL, false, edit, 0);
}

static void partial(device_power_status_t v)
{
    unsigned missing = v.known > v.confirmed ? v.known - v.confirmed : 0;
    unsigned busy = LV_MIN(missing, v.busy);
    char text[64];
    bool grouped = device_group()->saved.id != 0;
    bool empty = grouped && !v.incoming && !v.known;
    mtg_page_heading(page.screen, !grouped ? "Wireless radio" :
                     empty ? "Sharing incomplete" :
                     v.incoming || !missing ? "Confirmation pending" : "Some replies missing");
    int y = MTG_PAGE_TITLE_BOTTOM;
    if (!grouped) {
        mtg_page_caption(page.screen, y, MTG_STATUS_HEIGHT, MTG_HEADING, "Wireless is still on.");
        small(y + MTG_STATUS_HEIGHT, MTG_CAPTION_HEIGHT * 2, page.notice ? page.notice :
              "You left the group. You cannot retry.\nOther trackers may already be off.\nChoose what to do on this tracker.");
    } else if (empty) {
        mtg_page_caption(page.screen, y, MTG_STATUS_HEIGHT, MTG_HEADING, "Wireless is still on here.");
        small(y + MTG_STATUS_HEIGHT, MTG_CAPTION_HEIGHT * 2, page.notice ? page.notice :
              !device_group_radio_ok() ? "Wireless is unavailable. Retry sharing\nor finish turning it off here.\nYour group stays saved." :
              "No other tracker confirmed. Retry sharing\nor finish turning off wireless here.\nYour group stays saved.");
        action("Retry", 2, MTG_SLOT_FULL, false, delivery_choice, RETRY);
    } else if (v.incoming) {
        mtg_page_caption(page.screen, y, MTG_STATUS_HEIGHT, MTG_HEADING, "Group change saved here.");
        small(y + MTG_STATUS_HEIGHT, MTG_CAPTION_HEIGHT * 2, page.notice ? page.notice :
              "The sender has not confirmed delivery.\nYou can retry or finish here. Other\ntrackers may already have turned off.");
        action("Retry", 2, MTG_SLOT_FULL, true, delivery_choice, RETRY);
    } else {
        snprintf(text, sizeof text, "%u of %u confirmed saving", v.confirmed, v.known);
        mtg_page_caption(page.screen, y, MTG_CAPTION_HEIGHT, MTG_HEADING, text);
        y += MTG_CAPTION_HEIGHT;
        snprintf(text, sizeof text, "%u busy    %u unconfirmed", busy, missing - busy);
        mtg_page_caption(page.screen, y, MTG_CAPTION_HEIGHT, MTG_CAPTION, missing ? text : "Final confirmation incomplete.");
        small(y + MTG_CAPTION_HEIGHT, 2 * MTG_CAPTION_HEIGHT, page.notice ? page.notice :
              "Some radios may already be off.\nFinish turns off wireless here.\nThe group change stays saved.");
        snprintf(text, sizeof text, "Retry %u", missing);
        action(missing ? text : "Retry", 2, MTG_SLOT_FULL, true, delivery_choice, RETRY);
    }
    action("Finish on this tracker", 1, MTG_SLOT_FULL, empty, delivery_choice, FINISH);
    action("Decide later", 0, MTG_SLOT_LEFT, false, delivery_choice, LATER);
    action("Keep on", 0, MTG_SLOT_RIGHT, false, keep_on, 0);
}

static void sending(device_power_status_t v)
{
    mtg_page_heading(page.screen, "Sharing radio off");
    int y = MTG_PAGE_TITLE_BOTTOM;
    char text[64];
    snprintf(text, sizeof text, "%u of %u confirmed saving", v.confirmed, v.known);
    mtg_page_caption(page.screen, y, MTG_STATUS_HEIGHT, MTG_HEADING, v.known ? text : "Looking for other trackers");
    y += MTG_STATUS_HEIGHT + MTG_SPACE_SM;
    if (v.known) {
        lv_obj_t *bar = mtg_progress_bar(page.screen, y);
        lv_bar_set_value(bar, 100 * v.confirmed / v.known, LV_ANIM_OFF);
    }
    small(y + MTG_SPACE_MD, MTG_CAPTION_HEIGHT * 2, page.notice ? page.notice : v.known ?
          "Wireless stays on while waiting for replies.\nFinish stops waiting and turns it off here.\nSome trackers may already be off." :
          "If none are found after a few seconds,\nwireless turns off here. Finish stops\nthe search early. Your group stays saved.");
    action("Finish on this tracker", 1, MTG_SLOT_FULL, false, delivery_choice, FINISH);
    action("Keep on", 0, MTG_SLOT_FULL, false, keep_on, 0);
}

static void delivery(void)
{
    device_power_status_t v = page.shown;
    device_power_reviewed();
    page.membership = device_group()->membership;
    page.revision = *group_revision(device_group(), PREF_RADIO);
    if (v.phase == POWER_SENDING) {
        if (v.incoming) {
            mtg_page_heading(page.screen, "Group radio change");
            mtg_status_message(page.screen, "Group change saved here.",
                               "Waiting for confirmation\nbefore switching off.\nTurn wireless on locally\nto resume your group.");
            action(page.direct ? "Back to play" : "Back to Power", 0, MTG_SLOT_FULL, false, dismiss, 0);
        } else sending(v);
        return;
    }
    if (v.phase == POWER_PARTIAL) { partial(v); return; }
    if (v.phase == POWER_COMPLETE) {
        mtg_page_heading(page.screen, "Wireless off");
        if (v.sender && !v.known) {
            mtg_status_message(page.screen, "No other tracker confirmed.",
                               "Your group stays saved.\nTurn wireless on here\nto reconnect.");
        } else {
            char text[64];
            snprintf(text, sizeof text, "%u of %u confirmed saving", v.confirmed, v.known);
            mtg_status_message(page.screen, v.incoming ? "Group change saved here." : text,
                v.sender && v.confirmed < v.known ?
                "Some replies were missing.\nSome radios may still be on.\nTurn each radio on locally.\nMembership is saved." :
                "Turn each radio on locally.\nSaved groups resume\nautomatically.");
        }
        action("Done", 0, MTG_SLOT_FULL, false, completed, 0);
        return;
    }
    if (v.phase == POWER_IDLE) {
        mtg_page_heading(page.screen, "Wireless radio");
        mtg_status_message(page.screen, "Wireless is on.", "The saved choice changed.");
        action(page.direct ? "Back to play" : "Back", 0, MTG_SLOT_FULL, false, dismiss, 0);
        return;
    }
    static const char *const reason[] = {
        [POWER_FREE] = "Waiting for safe shutdown.",
        [POWER_TRANSFER] = "A counter transfer is active.",
        [POWER_PAIRING] = "Pairing is in progress.",
        [POWER_UPDATE] = "Waiting for update work.",
        [POWER_STORAGE] = "Waiting for saved data."
    };
    if (v.phase == POWER_ERROR) {
        mtg_page_heading(page.screen, "Wireless needs attention");
        mtg_status_message(page.screen, "Could not stop the radio.", "Your settings stay saved.\nTrying again automatically.");
    } else if (v.phase == POWER_STOPPING) {
        mtg_page_heading(page.screen, "Turning wireless off");
        mtg_status_message(page.screen, "Shutdown pending", "Waiting for the radio\nto stop safely.");
        if (v.sender) {
            action("Keep on", 0, MTG_SLOT_FULL, false, keep_on, 0);
            return;
        }
    } else {
        mtg_page_heading(page.screen, "Wireless stays on");
        mtg_status_message(page.screen, reason[v.wait], v.incoming ?
            "The group chose Off.\nConfirmation waits until\nthis work finishes." :
            "Your choice is saved.\nShutdown will resume when\nthis work finishes.");
    }
    action(page.direct ? "Back to play" : "Back", 0, MTG_SLOT_LEFT, false, dismiss, 0);
    action("Keep on", 0, MTG_SLOT_RIGHT, false, keep_on, 0);
}

lv_obj_t *power_page_draw(lv_obj_t *screen)
{
    page.screen = screen;
    page.shown = device_power_status();
    page.view = current_view(page.shown);
    switch (page.view) {
    case LOCAL_STOP:
    case EDIT: return editor();
    case ASK: question(); break;
    case DELIVERY: delivery(); break;
    case EDIT_ERROR:
        mtg_page_heading(screen, "Power settings");
        mtg_status_message(screen, page.notice, "Your selections are still\navailable in Power.");
        action("Back to Power", 0, MTG_SLOT_FULL, false, edit, 0);
        break;
    case RADIO_ERROR:
        mtg_page_heading(screen, "Wireless unavailable");
        mtg_status_message(screen, "Trying again automatically.", "Your settings are saved.");
        action("Done", 0, MTG_SLOT_FULL, false, dismiss, 0);
        break;
    }
    return NULL;
}
