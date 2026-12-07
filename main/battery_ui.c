#include "battery_ui.h"
#include "ui_theme.h"

enum { BATTERY_WIDTH = 23, BOLT_SPACE = BATTERY_MARK_WIDTH - BATTERY_WIDTH };
static lv_obj_t *mark;
static lv_color_t ink;
static uint8_t bars;
static bool bolt;

void battery_ui_draw(lv_layer_t *layer, int left, int y, int scale, uint8_t count,
                     bool charging, lv_color_t color)
{
    int x = left + BOLT_SPACE * scale;
    lv_draw_rect_dsc_t frame;
    lv_draw_rect_dsc_init(&frame);
    frame.bg_opa = LV_OPA_TRANSP;
    frame.border_color = color;
    frame.border_width = scale + 1;
    frame.radius = 3 * scale;
    lv_draw_rect(layer, &frame, &(lv_area_t){x, y + scale, x + 20 * scale - 1, y + 13 * scale - 1});

    lv_draw_fill_dsc_t fill;
    lv_draw_fill_dsc_init(&fill);
    fill.color = color;
    lv_draw_fill(layer, &fill, &(lv_area_t){x + 21 * scale, y + 5 * scale,
                                           x + 23 * scale - 1, y + 9 * scale - 1});
    for (int i = 0; i < count; ++i) {
        int bar = x + (3 + 3 * i) * scale;
        lv_draw_fill(layer, &fill, &(lv_area_t){bar, y + 4 * scale, bar + 2 * scale - 1, y + 10 * scale - 1});
    }
    if (charging) mtg_draw_charging_bolt(layer, x - BOLT_SPACE, y + (scale - 1) * 7, color);
}

static void draw(lv_event_t *event)
{
    lv_area_t bounds;
    lv_obj_get_coords(mark, &bounds);
    battery_ui_draw(lv_event_get_layer(event), bounds.x1, bounds.y1, 1, bars, bolt, ink);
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
        lv_obj_set_size(mark, BATTERY_MARK_WIDTH, BATTERY_MARK_HEIGHT);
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
