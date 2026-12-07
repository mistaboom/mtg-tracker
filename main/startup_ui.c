#include "startup_ui.h"
#include "battery_ui.h"
#include "board_battery.h"
#include "ui_theme.h"
#include "update_label.h"
#include <stdio.h>
#include "src/misc/lv_area_private.h"
#include "mana.inc"

// Store only coverage in flash. Both halves of a partially lit symbol use
// the same mask, so the edge moves without allocating animation frames.
enum { SYMBOL_GAP = 12, GAUGE_SCALE = 2 };
static lv_image_dsc_t symbols[MANA_COUNT];
static lv_color_t colors[MANA_COUNT];
static lv_obj_t *strip, *gauge;
static mtg_label_box_t status, charge;
static int progress, phase, percent;
static bool charging;
static lv_color_t battery_ink;

static int lit_width(int i, int value)
{
    return MANA_SIZE * LV_CLAMP(0, value * MANA_COUNT - 100 * i, 100) / 100;
}

static void draw_mana(lv_event_t *event)
{
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t clip = layer->_clip_area, bounds;
    lv_obj_get_coords(strip, &bounds);
    lv_draw_image_dsc_t image;
    lv_draw_image_dsc_init(&image);
    image.recolor_opa = LV_OPA_COVER;
    int step = MANA_SIZE + SYMBOL_GAP;
    for (int i = 0; i < MANA_COUNT; ++i) {
        int x = bounds.x1 + i * step;
        lv_area_t area = {x, bounds.y1, x + MANA_SIZE - 1, bounds.y2};
        if (!lv_area_is_on(&area, &clip)) continue;
        image.src = &symbols[i];
        int edge = x + lit_width(i, progress);
        layer->_clip_area = clip;
        layer->_clip_area.x2 = LV_MIN(clip.x2, edge - 1);
        if (layer->_clip_area.x2 >= clip.x1 && edge > x) {
            image.recolor = colors[i];
            lv_draw_image(layer, &image, &area);
        }
        layer->_clip_area = clip;
        layer->_clip_area.x1 = LV_MAX(clip.x1, edge);
        if (layer->_clip_area.x1 <= clip.x2 && edge <= area.x2) {
            image.recolor = lv_color_hex(0x555d5b);
            lv_draw_image(layer, &image, &area);
        }
    }
    layer->_clip_area = clip;
}

static void set_progress(int next)
{
    if (progress == next) return;
    lv_area_t bounds;
    lv_obj_get_coords(strip, &bounds);
    int step = MANA_SIZE + SYMBOL_GAP;
    for (int i = 0; i < MANA_COUNT; ++i) {
        int a = lit_width(i, progress), b = lit_width(i, next);
        if (a == b) continue;
        int x = bounds.x1 + i * step;
        lv_area_t changed = {x + LV_MIN(a, b), bounds.y1, x + LV_MAX(a, b) - 1, bounds.y2};
        lv_obj_invalidate_area(strip, &changed);
    }
    progress = next;
}

static void draw_gauge(lv_event_t *event)
{
    lv_area_t bounds;
    lv_obj_get_coords(gauge, &bounds);
    battery_ui_draw(lv_event_get_layer(event), bounds.x1, bounds.y1, GAUGE_SCALE,
                    (percent + 19) / 20, charging, battery_ink);
}

static lv_obj_t *surface(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_clickable(obj, false);
    lv_obj_set_scrollable(obj, false);
    return obj;
}

void startup_ui_refresh(const update_snapshot_t *v)
{
    static const char *const steps[] = {
        [UPDATE_BOOT_WAIT] = "Starting up",
        [UPDATE_BOOT_RUNNING] = "Verifying firmware",
        [UPDATE_BOOT_STAGED] = "Verifying update",
        [UPDATE_BOOT_RESTART] = "Preparing restart",
        [UPDATE_BOOT_READY] = "Ready",
        [UPDATE_BOOT_UNAVAILABLE] = "Updates unavailable",
    };
    if (phase != (int)v->startup) {
        phase = v->startup;
        mtg_label_box_set_text(&status, steps[phase]);
    }
    set_progress(v->startup_percent);

    bool active;
    int value = board_battery_percent(&active);
    mtg_palette_t palette = mtg_palette();
    lv_color_t color = value <= 15 ? palette.battery_red : palette.accent;
    if (percent == value && charging == active && lv_color_eq(color, battery_ink)) return;
    percent = value;
    charging = active;
    battery_ink = color;
    lv_obj_set_hidden(gauge, value < 0);
    lv_obj_set_hidden(charge.label, value < 0);
    if (value < 0) return;
    char text[12];
    snprintf(text, sizeof(text), "%d%%", value);
    mtg_label_box_set_text(&charge, text);
    lv_obj_set_style_text_color(charge.label, color, 0);
    lv_obj_invalidate(gauge);
}

void startup_ui_create(lv_obj_t *parent, const update_snapshot_t *v)
{
    int w = lv_obj_get_content_width(parent), h = lv_obj_get_content_height(parent);
    lv_obj_t *page = surface(parent, 0, 0, w, h);
    lv_obj_set_style_bg_color(page, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
    lv_obj_update_layout(page);
    int margin = mtg_action_inset(w);
    mtg_role_box(page, "MTG Tracker", margin, h / 10, w - 2 * margin, h / 6, MTG_SECTION_NAME, true);
    int width = MANA_COUNT * MANA_SIZE + (MANA_COUNT - 1) * SYMBOL_GAP;
    strip = surface(page, (w - width) / 2, h * 46 / 100 - MANA_SIZE / 2, width, MANA_SIZE);
    for (int i = 0; i < MANA_COUNT; ++i) {
        mtg_theme_id_t id = mtg_theme_family_at(MTG_FAMILY_MANA_MONO, i);
        colors[i] = lv_color_hex(mtg_theme_colors(id).accent);
        symbols[i] = (lv_image_dsc_t){
            .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A8,
                       .w = MANA_SIZE, .h = MANA_SIZE, .stride = MANA_SIZE},
            .data_size = sizeof(mana_alpha[i]), .data = mana_alpha[i]
        };
    }
    lv_obj_add_event_cb(strip, draw_mana, LV_EVENT_DRAW_MAIN, NULL);
    status = mtg_label_box(page, margin, h * 59 / 100, w - 2 * margin, MTG_STATUS_HEIGHT, MTG_HEADING, false);
    int y = h * 78 / 100;
    gauge = surface(page, w / 2 - 94, y - 14, GAUGE_SCALE * BATTERY_MARK_WIDTH, GAUGE_SCALE * BATTERY_MARK_HEIGHT);
    lv_obj_add_event_cb(gauge, draw_gauge, LV_EVENT_DRAW_MAIN, NULL);
    charge = mtg_label_box(page, w / 2 - 16, y - 25, 108, 50, MTG_VALUE, true);
    char version[UPDATE_RUNNING_SIZE + 1];
    update_build_label(version, sizeof(version), v, LABEL_STARTUP);
    mtg_role_box(page, version, margin, h * 86 / 100, w - 2 * margin, MTG_CAPTION_HEIGHT, MTG_CAPTION, false);
    lv_obj_update_layout(page);
    progress = 0;
    phase = -1;
    percent = -2;
    startup_ui_refresh(v);
}
