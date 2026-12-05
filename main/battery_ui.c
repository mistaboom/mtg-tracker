#include "battery_ui.h"
#include "ui_theme.h"

enum { BATTERY_WIDTH = 23, BOLT_SPACE = 12, HEIGHT = 16 };
static lv_obj_t *mark;
static lv_color_t ink;
static uint8_t bars;
static bool bolt;

static void draw(lv_event_t *event)
{
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t bounds;
    lv_obj_get_coords(mark, &bounds);
    int x = bounds.x1 + BOLT_SPACE, y = bounds.y1;

    lv_draw_rect_dsc_t frame;
    lv_draw_rect_dsc_init(&frame);
    frame.bg_opa = LV_OPA_TRANSP;
    frame.border_color = ink;
    frame.border_width = 2;
    frame.radius = 3;
    lv_draw_rect(layer, &frame, &(lv_area_t){x, y + 1, x + 19, y + 12});

    lv_draw_fill_dsc_t fill;
    lv_draw_fill_dsc_init(&fill);
    fill.color = ink;
    lv_draw_fill(layer, &fill, &(lv_area_t){x + 21, y + 5, x + 22, y + 8});
    for (int i = 0; i < bars; ++i) {
        int left = x + 3 + 3 * i;
        lv_draw_fill(layer, &fill, &(lv_area_t){left, y + 4, left + 1, y + 9});
    }
    if (bolt) mtg_draw_charging_bolt(layer, bounds.x1, y, ink);
}

void battery_ui_update(battery_icon_t icon)
{
    if (icon.kind == BATTERY_HIDDEN) {
        if (mark && !lv_obj_is_hidden(mark)) lv_obj_set_hidden(mark, true);
        return;
    }
    mtg_palette_t p = mtg_palette();
    lv_color_t color = icon.kind == BATTERY_CRITICAL ? p.battery_red :
                       icon.kind == BATTERY_LOW || icon.kind == BATTERY_PAUSED ? p.battery_amber : p.battery_mint;
    bool charging = icon.kind == BATTERY_CHARGING;
    if (!mark) {
        // System layer is above the modal and swipe layers, outside their hit tests and snapshots.
        mark = lv_obj_create(lv_layer_sys());
        if (!mark) return;
        lv_obj_null_on_delete(&mark);
        lv_obj_remove_style_all(mark);
        lv_obj_set_clickable(mark, false);
        lv_obj_set_scrollable(mark, false);
        lv_obj_set_size(mark, BOLT_SPACE + BATTERY_WIDTH, HEIGHT);
        lv_obj_set_pos(mark, MTG_SCREEN_SIZE / 8 - BATTERY_WIDTH / 2 - BOLT_SPACE, MTG_SPACE_XS);
        lv_obj_add_event_cb(mark, draw, LV_EVENT_DRAW_MAIN, NULL);
    } else if (lv_obj_is_hidden(mark)) {
        lv_obj_set_hidden(mark, false);
    } else if (bars == icon.bars && bolt == charging && lv_color_eq(ink, color)) {
        return;
    }
    bars = icon.bars;
    bolt = charging;
    ink = color;
    lv_obj_invalidate(mark);
}
