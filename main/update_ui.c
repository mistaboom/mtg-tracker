#include "update_ui.h"
#include "startup_ui.h"
#include "device_transfers.h"
#include "device_update.h"
#include "page_slide.h"
#include "play_gesture.h"
#include "transfer_ui.h"
#include "ui_theme.h"
#include <inttypes.h>
#include <stdio.h>

static lv_obj_t *panel;
static uint32_t shown;
static uint8_t shown_font;
static bool painted, blocking, failed, revisiting, tried_restart;
static bool hold_startup;

static bool handoff_busy(void)
{
    return !device_transfers_can_leave() || transfer_ui_overlay_active();
}

static void choose(lv_event_t *event)
{
    // A transfer or a different release may have arrived since the press.
    update_snapshot_t v = device_update_snapshot();
    if (!painted || blocking || handoff_busy() || device_update_block_input() ||
        v.state != (revisiting ? UPDATE_DEFERRED : UPDATE_READY) ||
        shown != v.candidate.version) return;
    bool restart = (intptr_t)lv_event_get_user_data(event) != 0;
    if (revisiting && !restart) {
        revisiting = false; // Next power-on is already saved.
        return;
    }
    // The worker reports persistence errors. A second tap while the first
    // is queued is ignored by the command mailbox.
    if (device_update_choose(restart) && revisiting) tried_restart = true;
}

static void prompt(void)
{
    char version[32];
    snprintf(version, sizeof(version), "Version %" PRIu32, shown);
    mtg_page_heading(panel, "Firmware ready");
    if (failed)
        mtg_page_caption(panel, MTG_PAGE_TITLE_BOTTOM, MTG_CAPTION_HEIGHT, MTG_CAPTION,
                         revisiting ? "Could not restart. Try again." : "Could not save. Try again.");
    mtg_status_message(panel, version,
                       "Restarting may clear\nyour unsaved game.\nTo keep playing, choose\nNext power-on.");
    lv_obj_t *now = mtg_overlay_action(panel, "Restart now", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, &painted);
    lv_obj_t *later = mtg_overlay_action(panel, "Next power-on", MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, &painted);
    play_gesture_on_button(now, choose, true);
    play_gesture_on_button(later, choose, false);
}

bool update_ui_active(void)
{
    return panel != NULL;
}

bool update_ui_starting(void)
{
    return panel && blocking;
}

bool update_ui_revisit(void)
{
    if (handoff_busy() || device_update_block_input() ||
        device_update_snapshot().state != UPDATE_DEFERRED) return false;
    revisiting = true;
    tried_restart = false; // A dismissed restart error belongs to the previous visit.
    update_ui_refresh();
    if (!panel) revisiting = false;
    return revisiting;
}

void update_ui_begin(bool side_held)
{
    hold_startup = side_held && device_update_block_input();
    update_ui_refresh();
}

void update_ui_refresh(void)
{
    bool block = device_update_block_input();
    update_snapshot_t v = device_update_snapshot();
    // Only this UI task can latch a restart, but the worker can finish
    // between the two reads. Never repaint a completed check at zero.
    if (block && !device_update_block_input()) {
        block = false;
        v = device_update_snapshot();
    }
    // Hold only the view. Verification, trial confirmation, transfers and
    // battery sampling keep running. Yield to a handoff as soon as it can act.
    if (hold_startup && !block) {
        if (handoff_busy()) hold_startup = false;
        else {
            block = true;
            v.startup = v.verified ? UPDATE_BOOT_READY : UPDATE_BOOT_UNAVAILABLE;
            v.startup_percent = v.verified ? 100 : 0;
        }
    }
    // Suspend an unanswered choice during a handoff. Redraws alone must
    // never reopen the dialog after a successful defer.
    if (v.state != UPDATE_DEFERRED) revisiting = false;
    if (!block && (handoff_busy() || (v.state != UPDATE_READY && !revisiting))) {
        if (panel) lv_obj_delete(panel);
        return;
    }
    uint32_t version = v.candidate.version;
    bool error = v.choice_failed && (!revisiting || tried_restart);
    // Refit a visible prompt on a shared font change after release. The
    // pending decision, version binding and draw-before-tap guard survive.
    if (panel && blocking == block && (block || (shown == version && failed == error)) &&
        (shown_font == mtg_font_current() || mtg_input_pressed())) {
        // A newly arrived transfer may be drawn while activation is latched.
        if (block) startup_ui_refresh(&v);
        if (block && lv_obj_get_child(lv_layer_top(), -1) != panel)
            lv_obj_move_to_index(panel, -1);
        return;
    }
    page_slide_interrupt();
    bool creating = !panel;
    panel = mtg_overlay_prepare(panel, &painted);
    if (!panel) return;
    if (creating) lv_obj_null_on_delete(&panel);
    blocking = block;
    shown = version;
    failed = error;
    shown_font = mtg_font_current();
    if (block) {
        lv_obj_move_to_index(panel, -1);
        startup_ui_create(panel, &v);
    } else prompt();
    lv_obj_update_layout(panel);
}

void update_ui_service(uint32_t now, bool side_held)
{
    if (!side_held) hold_startup = false;
    device_update_tick(now, handoff_busy());
    update_ui_refresh();
}
