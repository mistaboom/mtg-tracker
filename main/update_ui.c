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
static mtg_label_box_t detail;
static uint32_t shown;
static bool painted, blocking, failed;

static void show_detail(bool error)
{
    failed = error;
    mtg_label_box_set_text(&detail, error ? "Could not save. Try again." :
                           "Restarting may clear\nyour unsaved game.\nTo keep playing, choose\nNext power-on.");
}

static bool handoff_busy(void)
{
    return !device_transfers_can_leave() || transfer_ui_overlay_active();
}

static void choose(lv_event_t *event)
{
    // A transfer or a different release may have arrived since the press.
    if (!painted || blocking || handoff_busy() || device_update_block_input() ||
        !device_update_ready() || shown != device_update_version()) return;
    bool restart = (intptr_t)lv_event_get_user_data(event) != 0;
    show_detail(!device_update_choose(restart));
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
    detail = mtg_page_caption(panel, top, upper - top - MTG_SPACE_XS, MTG_CAPTION, "");
    show_detail(device_update_choice_failed());
    action("Restart now", upper, button, true);
    action("Next power-on", lower, button, false);
}

bool update_ui_active(void)
{
    return panel != NULL;
}

void update_ui_refresh(void)
{
    bool busy = handoff_busy();
    bool block = device_update_block_input();
    if (!block && (busy || !device_update_ready())) {
        if (panel) lv_obj_delete(panel);
        return;
    }
    uint32_t version = device_update_version();
    if (panel && blocking == block && (block || shown == version)) {
        bool error = device_update_choice_failed();
        if (!block && error != failed) show_detail(error);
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
