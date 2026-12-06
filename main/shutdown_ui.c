#include "shutdown_ui.h"
#include "page_slide.h"
#include "play_gesture.h"
#include "ui_theme.h"
#include <stdio.h>
#include <string.h>

static lv_obj_t *panel, *bar;
static mtg_label_box_t count, waiting, detail;
static shutdown_view_t shown;
static bool painted, show_all;
static uint8_t font;

static void choose(lv_event_t *event)
{
    if (painted) shutdown_key_action((shutdown_action_t)(intptr_t)lv_event_get_user_data(event));
}

static void action(const char *label, int y, shutdown_action_t choice)
{
    // Reuse the modal's draw-before-press and repeat-tap guards, including
    // when a canceled shutdown uncovers another action in the same spot.
    bool small = choice == OFF_CANCEL;
    mtg_action_style_t style = choice == OFF_ALL || choice == OFF_RETRY ? MTG_ACTION_PRIMARY : MTG_ACTION_PLAIN;
    lv_obj_t *button = mtg_overlay_action(panel, label, small ? MTG_SLOT_LEFT : MTG_SLOT_FULL, style, &painted);
    if (small) lv_obj_align(button, LV_ALIGN_TOP_MID, 0, y);
    else lv_obj_set_y(button, y);
    play_gesture_on_button(button, choose, choice);
}

static void draw(shutdown_view_t view, bool grouped)
{
    int height = lv_obj_get_content_height(panel);
    int middle = height / 2;
    int top = middle - MTG_STATUS_HEIGHT - MTG_CAPTION_HEIGHT;
    int footer = mtg_action_y(panel, 0);
    bar = NULL;
    switch (view) {
    case OFF_HOLD:
        mtg_page_caption(panel, top, MTG_STATUS_HEIGHT, MTG_SECTION_TITLE, "Hold to power off");
        bar = mtg_progress_bar(panel, middle - MTG_PROGRESS_HEIGHT / 2);
        mtg_page_caption(panel, middle + MTG_SPACE_MD, MTG_CAPTION_HEIGHT, MTG_CAPTION, "Release to cancel");
        break;
    case OFF_CHOOSE:
        mtg_page_caption(panel, top, MTG_STATUS_HEIGHT, MTG_SECTION_TITLE, "Release to power off");
        mtg_page_caption(panel, top + MTG_STATUS_HEIGHT, MTG_CAPTION_HEIGHT, MTG_HEADING, "this tracker");
        if (grouped) action("Shut Down All", middle + MTG_SPACE_MD, OFF_ALL);
        action("Cancel", footer, OFF_CANCEL);
        break;
    case OFF_FAREWELL:
        mtg_page_caption(panel, top, MTG_STATUS_HEIGHT, MTG_SECTION_TITLE, "Thanks for playing!");
        detail = mtg_page_caption(panel, top + MTG_STATUS_HEIGHT, MTG_STATUS_HEIGHT, MTG_HEADING, "");
        mtg_page_caption(panel, top + 2 * MTG_STATUS_HEIGHT, MTG_CAPTION_HEIGHT, MTG_CAPTION,
                         "Shutting down now");
        action("Cancel", footer, OFF_CANCEL);
        break;
    case OFF_SENDING:
    case OFF_PARTIAL: {
        bool partial = view == OFF_PARTIAL;
        mtg_page_heading(panel, partial ? "Shutdown incomplete" : "Group shutdown");
        int y = MTG_PAGE_TITLE_BOTTOM;
        count = mtg_page_caption(panel, y, MTG_STATUS_HEIGHT, MTG_HEADING, "");
        y += MTG_STATUS_HEIGHT;
        bar = mtg_progress_bar(panel, y);
        y += MTG_PROGRESS_HEIGHT + MTG_SPACE_XS;
        waiting = mtg_page_caption(panel, y, MTG_CAPTION_HEIGHT, MTG_CAPTION, "");
        y += MTG_CAPTION_HEIGHT;
        int bottom = partial ? mtg_action_y(panel, 2) : footer;
        detail = mtg_page_caption(panel, y, bottom - y - MTG_ROW_GAP, partial ? MTG_NOTE : MTG_CAPTION, "");
        if (partial) {
            action("Retry", bottom, OFF_RETRY);
            action("Finish here", mtg_action_y(panel, 1), OFF_FINISH);
        }
        action("Cancel", footer, OFF_CANCEL);
        break;
    }
    case OFF_RECEIVING:
        mtg_page_heading(panel, "Group shutdown");
        detail = mtg_page_caption(panel, top, 3 * MTG_STATUS_HEIGHT, MTG_HEADING, "");
        break;
    case OFF_NOTICE:
        detail = mtg_page_caption(panel, MTG_SPACE_MD, height - 2 * MTG_SPACE_MD, MTG_SECTION_TITLE, "");
        break;
    case OFF_HIDE: break;
    }
}

static void set_text(mtg_label_box_t *box, const char *text)
{
    if (strcmp(lv_label_get_text(box->label), text)) mtg_label_box_set_text(box, text);
}

static void delivery(unsigned known, unsigned confirmed, unsigned busy, const char *message)
{
    char text[64];
    snprintf(text, sizeof text, "%u of %u confirmed", confirmed, known);
    set_text(&count, known ? text : shown == OFF_PARTIAL ? "No replies" : "Looking for other trackers");
    lv_obj_set_hidden(bar, !known);
    if (known) lv_bar_set_value(bar, 100 * confirmed / known, LV_ANIM_OFF);
    snprintf(text, sizeof text, "%u busy", busy);
    set_text(&waiting, busy ? text : "");
    set_text(&detail, message ? message : shown == OFF_PARTIAL ?
             "Finish here powers off this tracker.\nOthers may already be off." :
             "This tracker shuts down last.\nCancel keeps it on.");
}

void shutdown_ui_update(shutdown_view_t view, unsigned progress, bool grouped,
                        unsigned known, unsigned confirmed, unsigned busy, const char *message)
{
    if (view == OFF_HIDE) {
        if (panel) {
            page_slide_interrupt();
            lv_obj_delete(panel);
        }
        return;
    }

    // A changing count or progress value must leave the button under the
    // finger intact. Rebuild only for a new layout, swallowing any old touch.
    bool offer = view == OFF_CHOOSE && grouped;
    if (!panel || view != shown || offer != show_all || (font != mtg_font_current() && !mtg_input_pressed())) {
        page_slide_interrupt();
        bool creating = !panel;
        panel = mtg_overlay_prepare(panel, &painted);
        if (!panel) return;
        if (creating) {
            lv_obj_null_on_delete(&panel);
            // Stay above other dialogs, page slides and the timeout cover.
            lv_obj_set_parent(panel, lv_layer_sys());
            lv_obj_update_layout(panel);
        }
        shown = view;
        show_all = offer;
        font = mtg_font_current();
        draw(view, offer);
    }
    if (lv_obj_get_child(lv_layer_sys(), -1) != panel) lv_obj_move_to_index(panel, -1);
    switch (view) {
    case OFF_HOLD: lv_bar_set_value(bar, progress, LV_ANIM_OFF); break;
    case OFF_SENDING:
    case OFF_PARTIAL: delivery(known, confirmed, busy, message); break;
    case OFF_FAREWELL: set_text(&detail, message); break;
    case OFF_RECEIVING: set_text(&detail, message ? message : "Waiting for confirmation"); break;
    case OFF_NOTICE: set_text(&detail, message ? message : "Powering off"); break;
    default: break;
    }
}
