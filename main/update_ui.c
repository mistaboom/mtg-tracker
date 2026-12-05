#include "update_ui.h"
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

static void action(const char *text, int y, int height, bool restart)
{
    int width = lv_obj_get_content_width(panel) - 2 * MTG_SPACE_LG;
    lv_obj_t *button = mtg_action(panel, text, MTG_SPACE_LG, y, width, height,
                                  restart ? MTG_ACTION_PLAIN : MTG_ACTION_PRIMARY, NULL, 0);
    mtg_overlay_guard(button, &painted);
    play_gesture_on_button(button, choose, restart);
}

static void prompt(void)
{
    char version[32];
    snprintf(version, sizeof(version), "Version %" PRIu32, shown);
    int height = lv_obj_get_content_height(panel);
    int button = (height - 2 * MTG_FOOTER_INSET) / 5;
    int lower = mtg_footer_y(height, button);
    int upper = lower - MTG_SPACE_SM - button;
    mtg_page_heading(panel, "Firmware ready");
    mtg_page_caption(panel, MTG_PAGE_TITLE_BOTTOM, MTG_SPACE_LG, MTG_HEADING, version);
    int top = MTG_PAGE_TITLE_BOTTOM + MTG_SPACE_LG;
    if (failed) {
        mtg_page_caption(panel, top, MTG_SPACE_LG, MTG_CAPTION,
                         revisiting ? "Could not restart. Try again." : "Could not save. Try again.");
        top += MTG_SPACE_LG;
    }
    mtg_page_caption(panel, top, upper - top - MTG_SPACE_XS, MTG_CAPTION,
                     "Restarting may clear\nyour unsaved game.\nTo keep playing, choose\nNext power-on.");
    action("Restart now", upper, button, true);
    action("Next power-on", lower, button, false);
}

bool update_ui_active(void)
{
    return panel != NULL;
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

void update_ui_refresh(void)
{
    bool block = device_update_block_input();
    update_snapshot_t v = device_update_snapshot();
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
        int top = (lv_obj_get_content_height(panel) - MTG_MIN_TOUCH) / 2;
        mtg_page_caption(panel, top, MTG_MIN_TOUCH, MTG_SECTION_TITLE, "Checking firmware...");
    } else prompt();
    lv_obj_update_layout(panel);
}

void update_ui_service(uint32_t now)
{
    device_update_tick(now, handoff_busy());
    update_ui_refresh();
}
