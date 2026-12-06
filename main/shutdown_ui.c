#include "shutdown_ui.h"
#include "ui_theme.h"
#include <string.h>

enum {
    WIDTH = MTG_SCREEN_SIZE - 4 * MTG_PAGE_INSET,
    HEIGHT = MTG_TITLE_HEIGHT + MTG_PROGRESS_HEIGHT + MTG_SPACE_SM,
};

static lv_obj_t *panel, *bar;
static mtg_label_box_t caption;
static uint8_t font;

void shutdown_ui_update(unsigned progress, const char *message)
{
    if (!message) {
        if (panel) lv_obj_delete(panel);
        return;
    }

    // Stay above dialogs and the screen timeout cover without taking touch
    // events or moving the underlying page. Only the bar changes each tick.
    lv_obj_t *layer = lv_layer_sys();
    if (!panel) {
        panel = lv_obj_create(layer);
        if (!panel) return;
        lv_obj_null_on_delete(&panel);
        lv_obj_remove_style_all(panel);
        lv_obj_set_scrollable(panel, false);
        lv_obj_set_clickable(panel, false);
        mtg_style_screen(panel);
        lv_obj_set_style_radius(panel, MTG_BUTTON_RADIUS, 0);
        lv_obj_set_style_outline_width(panel, MTG_LINE_WIDTH, 0);
        lv_obj_set_size(panel, WIDTH, HEIGHT);
        lv_obj_center(panel);
        lv_obj_update_layout(panel);
        caption = mtg_label_box(panel, MTG_SPACE_SM, 0, WIDTH - 2 * MTG_SPACE_SM,
                                MTG_TITLE_HEIGHT, MTG_SECTION_TITLE, false);
        bar = mtg_progress_bar(panel, MTG_TITLE_HEIGHT);
    }
    if (lv_obj_get_child(layer, -1) != panel) lv_obj_move_to_index(panel, -1);
    lv_color_t accent = mtg_palette().accent;
    if (!lv_color_eq(lv_obj_get_style_outline_color(panel, 0), accent))
        lv_obj_set_style_outline_color(panel, accent, 0);
    if (lv_obj_is_hidden(bar) != (progress > 100)) {
        lv_obj_set_hidden(bar, progress > 100);
        lv_obj_set_height(panel, progress > 100 ? MTG_TITLE_HEIGHT : HEIGHT);
    }
    if (font != mtg_font_current() || strcmp(message, lv_label_get_text(caption.label))) {
        font = mtg_font_current();
        mtg_label_box_set_text(&caption, message);
    }
    if (progress <= 100) lv_bar_set_value(bar, progress, LV_ANIM_OFF);
}
