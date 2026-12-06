#include "ui_theme.h"
#include "board_display.h"
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include "src/misc/lv_area_private.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "src/core/lv_obj_event_private.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

// LVGL controls refer to these shared styles by purpose. Two roles can have
// exactly the same RGB in one theme and diverge on the next theme change.
typedef enum {
    FILL_PAGE, FILL_FOCUS, FILL_SURFACE, FILL_PRESSED, FILL_ACCENT, FILL_ACCENT_PRESSED,
    BORDER_ACCENT, BORDER_MUTED,
    FILL_BODY, FILL_MUTED, FILL_TRAY_WALL, BORDER_TITLE,
    INK_TEXT, INK_MUTED, INK_TITLE, INK_ACCENT, INK_ACTION, INK_ON_ACCENT, STYLE_COUNT
} color_style_t;

typedef struct { lv_style_prop_t property; size_t offset; } style_source_t;
#define COLOR(prop, role) {LV_STYLE_##prop##_COLOR, offsetof(mtg_palette_t, role)}
static const style_source_t sources[STYLE_COUNT] = {
    [FILL_PAGE] = COLOR(BG, background), [FILL_FOCUS] = COLOR(BG, focused),
    [FILL_SURFACE] = COLOR(BG, surface), [FILL_PRESSED] = COLOR(BG, surface_pressed),
    [FILL_ACCENT] = COLOR(BG, accent), [FILL_ACCENT_PRESSED] = COLOR(BG, accent_pressed),
    [FILL_BODY] = COLOR(BG, text),
    [FILL_MUTED] = COLOR(BG, muted), [FILL_TRAY_WALL] = COLOR(BG, tray_wall),
    [BORDER_MUTED] = COLOR(BORDER, muted),
    [BORDER_ACCENT] = COLOR(BORDER, accent), [BORDER_TITLE] = COLOR(BORDER, title),
    [INK_TEXT] = COLOR(TEXT, text), [INK_MUTED] = COLOR(TEXT, muted),
    [INK_TITLE] = COLOR(TEXT, title), [INK_ACCENT] = COLOR(TEXT, accent),
    [INK_ACTION] = COLOR(TEXT, action_ink), [INK_ON_ACCENT] = COLOR(TEXT, on_accent),
};
#undef COLOR

static lv_style_t shared_styles[STYLE_COUNT];
static mtg_theme_id_t current_theme = MTG_THEME_INVALID;
static mtg_palette_t active_palette, preview_palette;
static bool building_preview;
static lv_opa_t section_fade;
static uint8_t current_font = MTG_FONT_DEFAULT;

void mtg_font_select(uint8_t id)
{
    current_font = mtg_font_valid(id) ? id : MTG_FONT_DEFAULT;
}

uint8_t mtg_font_current(void)
{
    return current_font;
}

static lv_color_t style_color(const mtg_palette_t *palette, color_style_t style)
{
    if (style == FILL_FOCUS && section_fade) {
        if (section_fade == LV_OPA_COVER) return palette->background;
        return lv_color_mix(palette->background, palette->focused, section_fade);
    }
    return *(const lv_color_t *)((const char *)palette + sources[style].offset);
}

static void bind_color(lv_obj_t *obj, color_style_t style, lv_style_selector_t selector)
{
    if (building_preview) {
        // A candidate stays visible while off-screen game controls use the saved theme.
        lv_style_value_t value = {.color = style_color(&preview_palette, style)};
        lv_obj_set_local_style_prop(obj, sources[style].property, value, selector);
    } else {
        lv_obj_add_style(obj, &shared_styles[style], selector);
    }
}

void mtg_theme_select(mtg_theme_id_t id)
{
    if (!mtg_theme_valid(id)) id = MTG_THEME_DEFAULT;
    if (id == current_theme) return;
    bool first = current_theme == MTG_THEME_INVALID;
    current_theme = id;
    active_palette = mtg_palette_for(id);
    for (unsigned i = 0; i < STYLE_COUNT; ++i) {
        if (first) lv_style_init(&shared_styles[i]);
        lv_style_value_t value = {.color = style_color(&active_palette, i)};
        lv_style_set_prop(&shared_styles[i], sources[i].property, value);
    }
    if (!first) lv_obj_report_style_change(NULL);
}

void mtg_theme_preview(mtg_theme_id_t id)
{
    building_preview = mtg_theme_valid(id);
    if (building_preview) preview_palette = id == current_theme ? active_palette : mtg_palette_for(id);
}

mtg_theme_id_t mtg_theme_current(void)
{
    return current_theme;
}

mtg_palette_t mtg_palette(void)
{
    return active_palette;
}

typedef struct {
    color_style_t ink;
    unsigned compact_px, expanded_px;
} text_style_t;

// All roles share alignment, the selected family and the same shrinking rules.
// Zero lets a number grow to the largest face its box can hold.
#define TITLE_STYLE {INK_TITLE, MTG_TEXT_BODY, MTG_TEXT_TITLE}
#define HEADING_STYLE {INK_TEXT, MTG_TEXT_BODY, MTG_TEXT_DISPLAY}
static const text_style_t text_styles[] = {
    [MTG_SECTION_TITLE]   = TITLE_STYLE,
    [MTG_STAT_DETAIL]     = {INK_TEXT, MTG_TEXT_BODY, MTG_TEXT_BODY},
    [MTG_SECTION_NAME]    = {INK_TITLE, MTG_TEXT_BODY, MTG_TEXT_DISPLAY},
    [MTG_SECTION_NUMBER]  = {INK_ACCENT, MTG_TEXT_EMPHASIS, 136},
    [MTG_PAPER_STATS]     = {INK_ACCENT, MTG_TEXT_EMPHASIS, 192},
    [MTG_SECTION_SUMMARY] = {INK_TITLE, MTG_TEXT_TITLE, MTG_TEXT_TITLE},
    [MTG_HEADING]         = HEADING_STYLE,
    [MTG_TRAY_TITLE]      = HEADING_STYLE,
    [MTG_CAPTION]         = {INK_MUTED, MTG_TEXT_BODY, MTG_TEXT_TITLE},
    [MTG_NOTE]            = {INK_TITLE, MTG_TEXT_SMALL, MTG_TEXT_SMALL},
    [MTG_HINT]            = {INK_MUTED, MTG_TEXT_SMALL, MTG_TEXT_SMALL},
    // Give values the accent even when there is no active primary action.
    // Action ink also stays readable over a pressed, material-tinted row.
    [MTG_VALUE]          = {INK_ACTION, MTG_TEXT_BODY, MTG_TEXT_TITLE},
    [MTG_ROW_DETAIL]     = {INK_ACTION, MTG_TEXT_SMALL, MTG_TEXT_TITLE},
    [MTG_FEATURE_NUMBER]  = {INK_ACCENT, MTG_TEXT_TITLE, MTG_TEXT_DISPLAY},
};
#undef TITLE_STYLE
#undef HEADING_STYLE

lv_obj_t *mtg_divider_create(lv_obj_t *parent, int width)
{
    lv_obj_t *line = lv_obj_create(parent);
    lv_obj_remove_style_all(line);
    lv_obj_set_clickable(line, false);
    lv_obj_set_scrollable(line, false);
    lv_obj_set_size(line, width, MTG_LINE_WIDTH);
    bind_color(line, FILL_ACCENT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_80, 0);
    return line;
}

typedef enum {
    GRADIENT_FLOOR, GRADIENT_TOP_WALL, GRADIENT_BOTTOM_WALL,
    GRADIENT_COUNT
} gradient_role_t;

// Repeat a narrow strip across the surface. Each row holds eight copies of a
// 4-pixel Bayer pattern, so the renderer can copy whole runs in panel byte order.
enum { GRADIENT_TILE_WIDTH = 32, DITHER_SIDE = 4 };

typedef struct {
    lv_image_dsc_t image;
    lv_color_t top, bottom;
    uint16_t *pixels;
    int capacity, tried_height;
} gradient_tile_t;

static gradient_tile_t gradient_tiles[GRADIENT_COUNT];

static uint16_t dithered_rgb565(lv_color_t color, unsigned threshold)
{
    // Choose neighboring panel levels in proportion to the 8-bit channel.
    unsigned r = (color.red * 31 * 16 + threshold * 255) / (255 * 16);
    unsigned g = (color.green * 63 * 16 + threshold * 255) / (255 * 16);
    unsigned b = (color.blue * 31 * 16 + threshold * 255) / (255 * 16);
    return (r << 11) | (g << 5) | b;
}

static bool prepare_gradient_tile(gradient_tile_t *tile, int h, lv_color_format_t cf,
                                  lv_color_t top, lv_color_t bottom)
{
    if (tile->image.header.h == h && tile->image.header.cf == cf &&
        lv_color_eq(tile->top, top) && lv_color_eq(tile->bottom, bottom)) return true;
    if (h > tile->capacity && h == tile->tried_height) return false;
    if (tile->image.data) lv_image_cache_drop(&tile->image);
    if (h > tile->capacity) {
        size_t bytes = (size_t)h * GRADIENT_TILE_WIDTH * sizeof(uint16_t);
#ifdef ESP_PLATFORM
        uint16_t *pixels = heap_caps_realloc(tile->pixels, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
        uint16_t *pixels = realloc(tile->pixels, bytes);
#endif
        tile->tried_height = h;
        if (!pixels) return false;
        tile->pixels = pixels;
        tile->capacity = h;
    }
    static const uint8_t bayer[DITHER_SIDE][DITHER_SIDE] = {
        { 0,  8,  2, 10}, {12,  4, 14,  6}, { 3, 11,  1,  9}, {15,  7, 13,  5}
    };
    for (int y = 0; y < h; ++y) {
        lv_color_t color = lv_color_mix(bottom, top, y * 255 / LV_MAX(1, h - 1));
        uint16_t *row = tile->pixels + y * GRADIENT_TILE_WIDTH;
        for (int x = 0; x < DITHER_SIDE; ++x) {
            uint16_t pixel = dithered_rgb565(color, bayer[y % DITHER_SIDE][x]);
            row[x] = cf == LV_COLOR_FORMAT_RGB565_SWAPPED ? __builtin_bswap16(pixel) : pixel;
        }
        for (int x = DITHER_SIDE; x < GRADIENT_TILE_WIDTH; x += DITHER_SIDE)
            memcpy(row + x, row, DITHER_SIDE * sizeof(*row));
    }
    tile->image = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = cf, .w = GRADIENT_TILE_WIDTH, .h = h,
                   .stride = GRADIENT_TILE_WIDTH * sizeof(uint16_t)},
        .data = (uint8_t *)tile->pixels, .data_size = h * GRADIENT_TILE_WIDTH * sizeof(uint16_t)
    };
    tile->top = top;
    tile->bottom = bottom;
    return true;
}

static void draw_material_gradient(lv_layer_t *layer, const lv_area_t *area, gradient_role_t role,
                                   lv_color_t top, lv_color_t bottom)
{
    int h = lv_area_get_height(area);
    if (h <= 0 || !lv_area_is_on(area, &layer->_clip_area)) return;
    gradient_tile_t *tile = &gradient_tiles[role];
    lv_color_format_t cf = layer->color_format == LV_COLOR_FORMAT_RGB565_SWAPPED ?
                           LV_COLOR_FORMAT_RGB565_SWAPPED : LV_COLOR_FORMAT_RGB565;
    if (prepare_gradient_tile(tile, h, cf, top, bottom)) {
        lv_draw_image_dsc_t image;
        lv_draw_image_dsc_init(&image);
        image.src = &tile->image;
        image.tile = true;
        lv_draw_image(layer, &image, area);
    } else {
        lv_draw_fill_dsc_t fill;
        lv_draw_fill_dsc_init(&fill);
        lv_color_t stops[] = {top, bottom};
        lv_grad_init_stops(&fill.grad, stops, NULL, NULL, 2);
        lv_grad_vertical_init(&fill.grad);
        lv_draw_fill(layer, &fill, area);
    }
}

static void check_opaque_rect(lv_event_t *event)
{
    lv_cover_check_info_t *info = lv_event_get_param(event);
    if (info->res == LV_COVER_RES_MASKED) return;
    lv_area_t bounds;
    lv_obj_get_coords(lv_event_get_current_target(event), &bounds);
    if (lv_area_is_in(info->area, &bounds, 0)) info->res = LV_COVER_RES_COVER;
}

void mtg_mark_opaque_rect(lv_obj_t *obj)
{
    lv_obj_add_event_cb(obj, check_opaque_rect, LV_EVENT_COVER_CHECK, NULL);
}

void mtg_fade_section(int32_t distance, int32_t width)
{
    // Fade only within a quarter screen of Tracker's resting position.
    // The navigator invalidates the moving pages, including the final reset.
    lv_opa_t fade = LV_MIN(LV_OPA_COVER, 4 * LV_OPA_COVER * distance / width);
    if (fade == section_fade) return;
    section_fade = fade;
    lv_style_set_bg_color(&shared_styles[FILL_FOCUS], style_color(&active_palette, FILL_FOCUS));
}

void mtg_style_section(lv_obj_t *panel, bool expanded, bool divider)
{
    bind_color(panel, expanded ? FILL_FOCUS : FILL_PAGE, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    if (divider) mtg_divider_create(panel, lv_pct(100));
}

void mtg_draw_tray_floor(lv_layer_t *layer, const lv_area_t *floor)
{
    mtg_palette_t p = mtg_palette();
    // The upper wall casts shade onto the floor, which opens into light below.
    draw_material_gradient(layer, floor, GRADIENT_FLOOR,
                           mtg_material_shade(&p, 10),
                           mtg_material_shade(&p, 54));
}

static void tray_side_wall(lv_layer_t *layer, const lv_area_t *opening, const lv_area_t *floor,
                           bool right, lv_color_t shade)
{
    int outer_x = right ? opening->x2 + 1 : opening->x1;
    int inner_x = right ? floor->x2 + 1 : floor->x1;
    lv_area_t middle = {LV_MIN(outer_x, inner_x), floor->y1,
                        LV_MAX(outer_x, inner_x) - 1, floor->y2};
    lv_draw_fill_dsc_t fill;
    lv_draw_fill_dsc_init(&fill);
    fill.color = shade;
    lv_draw_fill(layer, &fill, &middle);

    // Only the corner wedges need polygon rasterization.
    lv_draw_triangle_dsc_t tip;
    lv_draw_triangle_dsc_init(&tip);
    tip.color = shade;
    tip.p[0] = (lv_point_precise_t){outer_x, opening->y1};
    tip.p[1] = (lv_point_precise_t){outer_x, floor->y1};
    tip.p[2] = (lv_point_precise_t){inner_x, floor->y1};
    lv_draw_triangle(layer, &tip);
    tip.p[0].y = opening->y2 + 1;
    tip.p[1].y = tip.p[2].y = floor->y2 + 1;
    lv_draw_triangle(layer, &tip);
}

void mtg_draw_tray(lv_layer_t *layer, const lv_area_t *opening, const lv_area_t *floor, bool top_divider)
{
    mtg_palette_t p = mtg_palette();
    lv_color_t edge = lv_color_mix(p.title, p.background, LV_OPA_70);
    // With upper-left light the top wall faces away, the bottom catches the
    // most light, and the right wall sits between the two.
    lv_area_t top = {opening->x1, opening->y1, opening->x2, floor->y1 - 1};
    lv_area_t bottom = {opening->x1, floor->y2 + 1, opening->x2, opening->y2};
    draw_material_gradient(layer, &top, GRADIENT_TOP_WALL,
                           mtg_material_shade(&p, 31), mtg_material_shade(&p, 0));
    draw_material_gradient(layer, &bottom, GRADIENT_BOTTOM_WALL,
                           mtg_material_shade(&p, 59),
                           mtg_material_shade(&p, 113));
    tray_side_wall(layer, opening, floor, false, mtg_material_shade(&p, 32));
    tray_side_wall(layer, opening, floor, true, p.tray_wall);
    mtg_draw_tray_floor(layer, floor);

    lv_draw_rect_dsc_t outline;
    lv_draw_rect_dsc_init(&outline);
    outline.bg_opa = LV_OPA_TRANSP;
    outline.border_width = MTG_LINE_WIDTH;
    outline.border_color = edge;
    lv_draw_rect(layer, &outline, floor);

    // The lip casts a narrow contact shadow just inside the upper and left edges.
    lv_area_t inset = *floor;
    lv_area_increase(&inset, -outline.border_width, -outline.border_width);
    outline.border_color = lv_color_darken(mtg_material_shade(&p, 0), LV_OPA_30);
    outline.border_side = LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT;
    lv_draw_rect(layer, &outline, &inset);

    lv_draw_line_dsc_t wall;
    lv_draw_line_dsc_init(&wall);
    wall.color = edge;
    wall.width = outline.border_width;
    if (top_divider) {
        wall.p1 = (lv_point_precise_t){opening->x1, opening->y1 + outline.border_width / 2};
        wall.p2 = (lv_point_precise_t){opening->x2, opening->y1 + outline.border_width / 2};
        lv_draw_line(layer, &wall);
    }
    for (unsigned corner = 0; corner < 4; ++corner) {
        bool right = corner & 1, bottom = corner & 2;
        wall.p1 = (lv_point_precise_t){right ? opening->x2 : opening->x1, bottom ? opening->y2 : opening->y1};
        wall.p2 = (lv_point_precise_t){right ? floor->x2 : floor->x1, bottom ? floor->y2 : floor->y1};
        lv_draw_line(layer, &wall);
    }
}

static void mtg_style_scrollbar(lv_obj_t *list)
{
    bind_color(list, FILL_MUTED, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(list, LV_OPA_60, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(list, 3, LV_PART_SCROLLBAR);
}

void mtg_style_brightness_slider(lv_obj_t *slider)
{
    lv_obj_remove_style_all(slider);
    const lv_style_selector_t parts[] = {LV_PART_MAIN, LV_PART_INDICATOR, LV_PART_KNOB};
    const color_style_t colors[] = {FILL_SURFACE, FILL_ACCENT, FILL_BODY};
    for (unsigned i = 0; i < sizeof(parts) / sizeof(parts[0]); ++i) {
        bind_color(slider, colors[i], parts[i]);
        lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, parts[i]);
        lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, parts[i]);
    }
    lv_obj_set_style_pad_all(slider, MTG_SPACE_XS, LV_PART_KNOB);
    lv_obj_set_height(slider, MTG_SLIDER_HEIGHT);
    lv_obj_set_ext_click_area(slider, LV_MAX(0, (MTG_MIN_TOUCH - MTG_SLIDER_HEIGHT) / 2));
}

lv_obj_t *mtg_progress_bar(lv_obj_t *parent, int y)
{
    int width = lv_obj_get_content_width(parent);
    int inset = mtg_action_inset(width) + MTG_SPACE_SM;
    lv_obj_t *bar = lv_bar_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_set_clickable(bar, false);
    lv_obj_set_scrollable(bar, false);
    lv_obj_set_size(bar, width - 2 * inset, MTG_PROGRESS_HEIGHT);
    lv_obj_set_pos(bar, inset, y);
    bind_color(bar, FILL_SURFACE, LV_PART_MAIN);
    bind_color(bar, FILL_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    return bar;
}

void mtg_button_disable(lv_obj_t *button)
{
    lv_obj_add_state(button, LV_STATE_DISABLED);
}

void mtg_style_screen(lv_obj_t *screen)
{
    bind_color(screen, FILL_PAGE, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    bind_color(screen, INK_TEXT, 0);
    lv_obj_set_style_text_font(screen, MTG_FONT_BODY, 0);
}

lv_obj_t *mtg_screen_create(void)
{
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_remove_style_all(screen);
    lv_obj_set_scrollable(screen, false);
    mtg_style_screen(screen);
    return screen;
}

bool mtg_input_pressed(void)
{
    for (lv_indev_t *p = lv_indev_get_next(NULL); p; p = lv_indev_get_next(p))
        if (lv_indev_get_state(p) == LV_INDEV_STATE_PRESSED) return true;
    return false;
}

static void overlay_painted(lv_event_t *event)
{
    bool *painted = lv_event_get_user_data(event);
    *painted = true;
}

static void require_visible_overlay(lv_event_t *event)
{
    bool *painted = lv_event_get_user_data(event);
    lv_indev_t *p = lv_event_get_indev(event);
    if (p && !*painted) lv_indev_wait_release(p);
}

lv_obj_t *mtg_overlay_prepare(lv_obj_t *panel, bool *painted)
{
    if (!panel) {
        panel = lv_obj_create(lv_layer_top());
        if (!panel) return NULL;
        lv_obj_remove_style_all(panel);
        mtg_style_screen(panel);
        lv_obj_add_event_cb(panel, overlay_painted, LV_EVENT_DRAW_POST, painted);
        lv_obj_set_size(panel, lv_pct(100), lv_pct(100));
        lv_obj_set_scrollable(panel, false);
        lv_obj_set_clickable(panel, true);
        lv_obj_update_layout(panel);
    } else lv_obj_clean(panel);
    *painted = false;
    return panel;
}

static void mtg_overlay_guard(lv_obj_t *button, bool *painted)
{
    lv_obj_add_event_cb(button, require_visible_overlay, LV_EVENT_PRESSED, painted);
}

void mtg_guard_until_drawn(lv_obj_t *button, bool *painted)
{
    *painted = false;
    lv_obj_add_event_cb(button, overlay_painted, LV_EVENT_DRAW_POST, painted);
    mtg_overlay_guard(button, painted);
}

static lv_obj_t *mtg_label_create(lv_obj_t *parent, const char *text, const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_remove_style_all(label);
    lv_obj_set_style_text_font(label, font, 0);
    lv_label_set_text(label, text);
    lv_obj_set_clickable(label, false);
    lv_obj_set_scrollable(label, false);
    return label;
}

// A modal action can expose a different button in the same slot. Keep
// the remainder of that tap streak from committing or discarding a draft.
// Ordinary repeated keyboard and adjustment taps must still work.
static lv_indev_t *overlay_pointer;
static uint32_t overlay_tick;

static void remember_overlay_tap(lv_event_t *event)
{
    overlay_pointer = lv_event_get_indev(event);
    overlay_tick = lv_tick_get();
}

static void hit_button_face(lv_event_t *event)
{
    lv_obj_t *button = lv_event_get_current_target(event);
    // Once the button owns the press, keep the normal release tolerance.
    if (lv_indev_get_active_obj() == button) return;
    lv_hit_test_info_t *hit = lv_event_get_hit_test_info(event);
    lv_area_t face;
    lv_obj_get_coords(button, &face);
    hit->res = lv_area_is_point_on(&face, hit->point, lv_obj_get_style_radius(button, 0));
}

void mtg_action_press_on_face(lv_obj_t *button)
{
    lv_obj_set_adv_hittest(button, true);
    lv_obj_add_event_cb(button, hit_button_face, LV_EVENT_HIT_TEST, NULL);
}

static void check_button_release(lv_event_t *event)
{
    lv_indev_t *pointer = lv_event_get_indev(event);
    if (!pointer || lv_indev_get_type(pointer) != LV_INDEV_TYPE_POINTER) return;
    lv_point_t point;
    if (pointer == overlay_pointer && lv_tick_elaps(overlay_tick) <= LV_INDEV_DEF_DOUBLE_CLICK_TIME &&
        lv_indev_get_short_click_streak(pointer) > 1) {
        overlay_tick = lv_tick_get();
        lv_event_stop_processing(event);
        return;
    }
    overlay_pointer = NULL;
    lv_indev_get_point(pointer, &point);
    if (!lv_obj_hit_test(lv_event_get_current_target(event), &point))
        lv_event_stop_processing(event);
}

static lv_obj_t *mtg_button_create(lv_obj_t *parent, int32_t width, int32_t height, bool primary)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_remove_style_all(button);
    lv_obj_set_scrollable(button, false);
    lv_obj_set_size(button, LV_MAX(width, MTG_MIN_TOUCH), LV_MAX(height, MTG_MIN_TOUCH));
    lv_obj_set_style_radius(button, MTG_ACTION_RADIUS, 0);
    // Keep disabled labels legible even in low-contrast palettes. Removing
    // the filled surface signals that the action is unavailable.
    bind_color(button, FILL_PAGE, LV_STATE_DISABLED);
    bind_color(button, BORDER_MUTED, LV_STATE_DISABLED);
    bind_color(button, INK_MUTED, LV_STATE_DISABLED);
    lv_obj_set_style_border_width(button, MTG_HAIRLINE_WIDTH, LV_STATE_DISABLED);
    lv_obj_set_style_border_opa(button, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    bind_color(button, primary ? FILL_ACCENT : FILL_SURFACE, 0);
    bind_color(button, primary ? FILL_ACCENT_PRESSED : FILL_PRESSED, LV_STATE_PRESSED);
    // LVGL keeps the original press owner even when the finger lifts on a neighbor.
    lv_obj_add_event_cb(button, check_button_release, LV_EVENT_CLICKED | LV_EVENT_PREPROCESS, NULL);
    return button;
}

static const color_style_t action_inks[] = {
    [MTG_ACTION_PLAIN] = INK_TEXT, [MTG_ACTION_PRIMARY] = INK_ON_ACCENT, [MTG_ACTION_ACCENT_TEXT] = INK_ACTION,
    [MTG_ACTION_ABILITY] = INK_TITLE
};

static lv_obj_t *mtg_text_button(lv_obj_t *parent, const char *text, int32_t width, int32_t height, mtg_action_style_t style)
{
    lv_obj_t *button = mtg_button_create(parent, width, height, style == MTG_ACTION_PRIMARY);
    if (style == MTG_ACTION_ABILITY) {
        bind_color(button, FILL_PAGE, 0);
        bind_color(button, FILL_PAGE, LV_STATE_PRESSED);
        bind_color(button, BORDER_ACCENT, 0);
        lv_obj_set_style_radius(button, MTG_ABILITY_RADIUS, 0);
        lv_obj_set_style_border_width(button, MTG_LINE_WIDTH, 0);
        lv_obj_set_style_border_width(button, MTG_LINE_WIDTH + 1, LV_STATE_PRESSED);
    }
    lv_obj_t *label = mtg_label_create(button, text, MTG_FONT_BODY);
    bind_color(button, action_inks[style], 0);
    lv_obj_center(label);
    return button;
}

static void section_icon(lv_obj_t *circle, bool counter)
{
    lv_obj_set_style_radius(circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(circle, MTG_HAIRLINE_WIDTH, 0);
    bind_color(circle, BORDER_TITLE, 0);
    lv_obj_set_style_border_opa(circle, LV_OPA_50, 0);
    lv_obj_t *icon = mtg_label_create(circle, counter ? MTG_SYMBOL_COUNTER : LV_SYMBOL_EDIT,
                                      counter ? MTG_FONT_BODY : LV_FONT_DEFAULT);
    bind_color(icon, INK_TITLE, 0);
    lv_obj_center(icon);
}

lv_obj_t *mtg_section_button(lv_obj_t *parent, bool counter)
{
    lv_obj_t *button = mtg_button_create(parent, MTG_EDIT_SIZE, MTG_EDIT_SIZE, false);
    section_icon(button, counter);
    return button;
}

static lv_obj_t *flag_surface(lv_obj_t *button, int extension)
{
    lv_obj_t *panel = lv_obj_get_parent(button);
    int size = lv_obj_get_width(button);
    lv_obj_t *flag = lv_obj_create(panel);
    if (!flag) return NULL;
    lv_obj_remove_style_all(flag);
    lv_obj_set_clickable(flag, false);
    lv_obj_set_scrollable(flag, false);
    lv_obj_set_size(flag, size + extension, size);
    lv_obj_set_pos(flag, lv_obj_get_x(button) - extension, lv_obj_get_y(button));
    lv_obj_set_style_radius(flag, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_clip_corner(flag, true, 0);
    lv_obj_set_style_bg_opa(flag, LV_OPA_COVER, 0);
    bind_color(flag, FILL_SURFACE, 0);
    lv_obj_move_to_index(button, -1);
    return flag;
}

static int flag_width(const char *text, unsigned px)
{
    // Use the same family and reference face as the shared fitted labels.
    int width = 0;
    const uint8_t faces[] = {current_font, MTG_FONT_DEFAULT};
    for (unsigned i = 0; i < 2; ++i) {
        lv_point_t measured;
        lv_text_get_size(&measured, text, mtg_font_face(faces[i], px), 0, 0,
                         LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
        width = LV_MAX(width, measured.x);
    }
    return width;
}

lv_obj_t *mtg_detail_flag(lv_obj_t *button, bool counter, const char *value)
{
    const char *caption = counter ? "Counter" : "Base";
    int size = lv_obj_get_width(button);
    int left = MTG_SPACE_SM, right = MTG_SPACE_XS;
    int width = flag_width(caption, MTG_TEXT_SMALL);
    int top = 0, split = size;
    if (value) {
        int caption_h = mtg_font_face(current_font, MTG_TEXT_SMALL)->line_height;
        int value_h = LV_MIN(size - caption_h, MTG_FONT_BODY->line_height);
        top = (size - caption_h - value_h) / 2;
        split = top + caption_h;
        width = LV_MAX(width, flag_width(value, value_h < MTG_FONT_BODY->line_height
                                               ? MTG_TEXT_SMALL : MTG_TEXT_BODY));
    }
    width = LV_MIN(width + 2, lv_obj_get_x(button) - MTG_SECTION_EDGE - left - right);
    lv_obj_t *flag = flag_surface(button, left + width + right);
    if (!flag) return NULL;
    mtg_role_box(flag, caption, left, top, width, split - top, MTG_NOTE, false);
    if (value) mtg_role_box(flag, value, left, split, width, size - split - top, MTG_STAT_DETAIL, true);
    return flag;
}

lv_obj_t *mtg_hide_track(lv_obj_t *button, int travel, lv_obj_t **target)
{
    lv_obj_t *track = flag_surface(button, travel);
    if (!track) return NULL;
    int size = lv_obj_get_width(button);
    lv_obj_t *ghost = lv_obj_create(track);
    lv_obj_remove_style_all(ghost);
    lv_obj_set_clickable(ghost, false);
    lv_obj_set_scrollable(ghost, false);
    lv_obj_set_size(ghost, size, size);
    lv_obj_set_style_radius(ghost, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ghost, MTG_HAIRLINE_WIDTH, 0);
    bind_color(ghost, BORDER_TITLE, 0);
    lv_obj_t *cross = mtg_label_create(ghost, "×", mtg_font_face(current_font, MTG_TEXT_TITLE));
    bind_color(cross, INK_TITLE, 0);
    lv_obj_center(cross);
    lv_obj_t *arrow = mtg_label_create(track, LV_SYMBOL_LEFT, LV_FONT_DEFAULT);
    bind_color(arrow, INK_MUTED, 0);
    lv_obj_center(arrow);
    *target = ghost;
    return track;
}

// Horizontal and vertical clearance from a label's center to the display edges.
typedef struct {
    int side, end, corner_radius;
} label_clearance_t;

static label_clearance_t label_clearance(const mtg_label_box_t *box)
{
    lv_obj_t *parent = lv_obj_get_parent(box->label);
    lv_obj_update_layout(parent);
    lv_area_t area;
    lv_obj_get_content_coords(parent, &area);
    // A page can be partway through a drag when its title is refreshed.
    // Fit against its settled corners so the text keeps its size as it moves.
    lv_area_t page;
    lv_obj_get_coords(lv_obj_get_screen(parent), &page);
    int width = lv_area_get_width(&page);
    int height = lv_area_get_height(&page);
    int x = area.x1 - page.x1 + box->left + box->width / 2;
    int y = area.y1 - page.y1 + box->top + box->height / 2;
    return (label_clearance_t){
        .side = LV_MIN(x, width - x),
        .end = LV_MIN(y, height - y),
        .corner_radius = LV_MIN(MTG_DISPLAY_CORNER_RADIUS, LV_MIN(width, height) / 2)
    };
}

static int line_width(const label_clearance_t *room, int line_height, int width)
{
    int inset = 0;
    int radius = room->corner_radius;
    int edge = LV_MAX(0, room->end - (line_height + 1) / 2);
    if (edge < radius) {
        int dy = radius - edge;
        inset = radius - (int)sqrtf((float)(radius * radius - dy * dy));
    }
    return LV_CLAMP(1, 2 * (room->side - inset) - MTG_SPACE_XS, width);
}

static unsigned fit_size(uint8_t id, const char *text, int32_t width, int32_t height, unsigned max_px,
                         const label_clearance_t *room)
{
    static const uint8_t sizes[] = {192, 136, 88, 80, 64, 48, 40, 32, 24, 16};
    const char *number = text;
    if (strncmp(number, "×", sizeof("×") - 1) == 0) number += sizeof("×") - 1;
    bool numeric = number[strspn(number, "+-/0123456789")] == '\0';
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        unsigned px = sizes[i];
        if ((max_px && px > max_px) || (px > 80 && !numeric)) continue;
        const lv_font_t *font = mtg_font_face(id, px);
        if (font->line_height > height) continue;
        lv_point_t size;
        lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
        int available = room ? line_width(room, font->line_height, width) : width;
        if (size.x > available || size.y > height) continue;
        // A narrower family should not jump to a larger tier for the same
        // label. Wider text can still step down to stay inside its control.
        if (id != MTG_FONT_DEFAULT) {
            lv_text_get_size(&size, text, mtg_font_face(MTG_FONT_DEFAULT, px),
                             0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
            if (size.x > available || size.y > height) continue;
        }
        return px;
    }
    return 16;
}

mtg_label_box_t mtg_label_box(lv_obj_t *parent, int x, int y, int width, int height,
                              mtg_text_role_t role, bool expanded)
{
    const text_style_t *style = &text_styles[role];
    lv_obj_t *label = mtg_label_create(parent, "", MTG_FONT_BODY);
    bind_color(label, style->ink, 0);
    lv_obj_set_width(label, width);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(label, x, y);
    if (role == MTG_TRAY_TITLE) {
        bind_color(label, FILL_TRAY_WALL, 0);
        lv_obj_set_style_bg_opa(label, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(label, MTG_TRAY_TITLE_RADIUS, 0);
    }
    return (mtg_label_box_t){
        .label = label, .left = x, .top = y, .width = width, .height = height,
        .max_px = expanded ? style->expanded_px : style->compact_px
    };
}

static void mtg_label_box_set_family_text(const mtg_label_box_t *box, const char *text, uint8_t id)
{
    label_clearance_t room = label_clearance(box);
    unsigned px = fit_size(id, text, box->width, box->height, box->max_px, &room);
    const lv_font_t *font = mtg_font_face(id, px);
    int width = line_width(&room, font->line_height, box->width);
    lv_obj_set_width(box->label, width);
    lv_obj_set_x(box->label, box->left + (box->width - width) / 2);
    lv_obj_set_style_text_font(box->label, font, 0);
    if (text != lv_label_get_text(box->label)) lv_label_set_text(box->label, text);
    lv_obj_set_y(box->label, box->top + (box->height - lv_obj_get_self_height(box->label)) / 2);
}

void mtg_label_box_set_text(const mtg_label_box_t *box, const char *text)
{
    mtg_label_box_set_family_text(box, text, current_font);
}

void mtg_label_box_refit(const mtg_label_box_t *box)
{
    mtg_label_box_set_text(box, lv_label_get_text(box->label));
}

void mtg_titled_value_set_text(const mtg_titled_value_t *boxes, const char *title, const char *value)
{
    mtg_label_box_t header = boxes->title;
    if (*value) {
        mtg_label_box_set_text(&boxes->value, value);
    } else {
        int height = boxes->value.top + boxes->value.height - header.top;
        header.height = height;
        lv_label_set_text(boxes->value.label, "");
    }
    mtg_label_box_set_text(&header, title);
}

mtg_label_box_t mtg_role_box(lv_obj_t *parent, const char *text, int x, int y, int width,
                             int height, mtg_text_role_t role, bool expanded)
{
    mtg_label_box_t box = mtg_label_box(parent, x, y, width, height, role, expanded);
    mtg_label_box_set_text(&box, text);
    return box;
}

mtg_label_box_t mtg_page_caption(lv_obj_t *parent, int y, int height, mtg_text_role_t role, const char *text)
{
    int width = lv_obj_get_content_width(parent);
    int inset = mtg_action_inset(width);
    return mtg_role_box(parent, text, inset, y, width - 2 * inset, height, role, role == MTG_SECTION_TITLE);
}

void mtg_status_message(lv_obj_t *parent, const char *title, const char *body)
{
    int top = MTG_STATUS_TOP;
    int bottom = mtg_action_y(parent, 0) - MTG_CAPTION_HEIGHT;
    mtg_page_caption(parent, top, MTG_STATUS_HEIGHT, MTG_HEADING, title);
    top += MTG_STATUS_HEIGHT;
    mtg_page_caption(parent, top, bottom - top, MTG_CAPTION, body);
}

mtg_label_box_t mtg_dialog_message(lv_obj_t *parent, const char *text)
{
    int footer = mtg_action_y(parent, 0);
    return mtg_page_caption(parent, MTG_SPACE_MD, footer - MTG_SPACE_MD - MTG_SPACE_SM, MTG_SECTION_TITLE, text);
}

mtg_label_box_t mtg_notice(lv_obj_t *parent, const char *text, lv_event_cb_t close)
{
    mtg_label_box_t message = mtg_dialog_message(parent, text);
    mtg_footer_action(parent, "Close", MTG_SLOT_FULL, MTG_ACTION_PLAIN, close, 0);
    return message;
}

mtg_label_box_t mtg_page_title(lv_obj_t *parent, const char *text)
{
    return mtg_page_caption(parent, MTG_TITLE_TOP, MTG_TITLE_HEIGHT, MTG_SECTION_TITLE, text);
}

lv_obj_t *mtg_page_heading(lv_obj_t *parent, const char *text)
{
    return mtg_page_title(parent, text).label;
}

static void fit_action(lv_obj_t *label, int width, int height)
{
    unsigned px = fit_size(current_font, lv_label_get_text(label), width, height, MTG_ACTION_TEXT, NULL);
    lv_obj_set_style_text_font(label, mtg_font_face(current_font, px), 0);
}

void mtg_action_set_text(lv_obj_t *button, const char *text)
{
    lv_obj_t *label = lv_obj_get_child(button, 0);
    if (!strcmp(lv_label_get_text(label), text)) return;
    lv_label_set_text(label, text);
    // A draft can change while its slider or adjustment surface owns a press.
    // Refit in the existing slot, without rebuilding controls or forcing layout.
    fit_action(label, lv_obj_get_style_width(label, 0), lv_obj_get_style_height(button, 0));
}

void mtg_edit_actions_update(lv_obj_t *leave, lv_obj_t *save, bool dirty)
{
    mtg_action_set_text(leave, dirty ? "Cancel" : "Back");
    lv_obj_set_state(save, LV_STATE_DISABLED, !dirty);
}

void mtg_refit_actions(lv_obj_t *page)
{
    // Numeric editors keep their draft and controls alive under Settings.
    lv_obj_update_layout(page);
    for (unsigned i = 0; i < lv_obj_get_child_count(page); ++i) {
        lv_obj_t *button = lv_obj_get_child(page, i);
        if (!lv_obj_check_type(button, &lv_button_class)) continue;
        lv_obj_t *label = lv_obj_get_child(button, 0);
        fit_action(label, lv_obj_get_width(label), lv_obj_get_height(button));
    }
}

static lv_obj_t *menu_row(lv_obj_t *parent, int x, int y, int width, int height, bool selected)
{
    lv_obj_t *row = mtg_button_create(parent, width, height, selected);
    lv_obj_set_style_radius(row, MTG_MENU_RADIUS, 0);
    lv_obj_set_pos(row, x, y);
    return row;
}

// Multi-line rows have distinct name and value inks. Both lines need the
// same contrasting ink when selected, and both follow the disabled state.
static void style_row_labels(lv_obj_t *row, bool selected)
{
    lv_obj_set_state_trickle(row, true);
    for (unsigned i = 0; i < lv_obj_get_child_count(row); ++i) {
        lv_obj_t *label = lv_obj_get_child(row, i);
        if (selected) bind_color(label, INK_ON_ACCENT, 0);
        bind_color(label, INK_MUTED, LV_STATE_DISABLED);
    }
}

lv_obj_t *mtg_font_row(lv_obj_t *parent, uint8_t id, int width, int y, bool selected)
{
    int height = MTG_MENU_ROW_HEIGHT;
    lv_obj_t *row = menu_row(parent, 0, y, width, height, selected);
    int inset = MTG_ROW_TEXT_INSET;
    int split = height / 2;
    mtg_label_box_t name = mtg_label_box(row, inset, 0, width - 2 * inset, split, MTG_HEADING, true);
    mtg_label_box_t digits = mtg_label_box(row, inset, split, width - 2 * inset, height - split,
                                          MTG_ROW_DETAIL, true);
    style_row_labels(row, selected);
    mtg_label_box_set_family_text(&name, mtg_font_name(id), id);
    mtg_label_box_set_family_text(&digits, "0123456789", id);
    return row;
}

static lv_obj_t *value_row(lv_obj_t *parent, const char *name, const char *detail, int x, int y,
                           int width, int height, bool selected, int margin)
{
    lv_obj_t *row = menu_row(parent, x, y, width, height, selected);
    int label_width = width - 2 * margin;
    int name_h = height * 3 / 5;
    const int pad = MTG_ACTION_PADDING / 2;
    mtg_label_box_t title = mtg_label_box(row, margin, pad, label_width, name_h - pad, MTG_HEADING, false);
    mtg_label_box_t value = mtg_label_box(row, margin, name_h, label_width, height - name_h - pad, MTG_ROW_DETAIL, false);
    style_row_labels(row, selected);
    mtg_label_box_set_text(&title, name);
    mtg_label_box_set_text(&value, detail);
    return row;
}

lv_obj_t *mtg_value_row(lv_obj_t *parent, const char *name, const char *detail, int x, int y,
                        int width, int height, bool selected, lv_event_cb_t cb, intptr_t arg)
{
    lv_obj_t *row = value_row(parent, name, detail, x, y, width, height, selected, MTG_ROW_TEXT_INSET);
    if (cb) lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, (void *)arg);
    return row;
}

enum { BOLT_W = 10, BOLT_H = 16, SMALL_W = 8, SMALL_H = 13, BOLT_GAP = 2, MAX_BOLTS = 3,
       BOLT_INSET = MTG_SPACE_XS + BOLT_GAP };

// Inclusive spans of the original charging symbol. Map both endpoints to
// whole pixels so the small diagonal stays solid down to its one-pixel tip.
static void draw_bolt(lv_layer_t *layer, int x, int y, lv_color_t ink, int width, int height)
{
    static const uint8_t spans[BOLT_H][2] = {
        {5,8}, {4,7}, {4,7}, {3,6}, {3,6}, {2,5}, {2,9}, {1,8},
        {0,7}, {4,6}, {3,5}, {3,5}, {3,4}, {2,3}, {1,2}, {1,1},
    };
    lv_draw_fill_dsc_t fill;
    lv_draw_fill_dsc_init(&fill);
    fill.color = ink;
    for (int i = 0; i < height; ++i) {
        int src = (i * (BOLT_H - 1) + (height - 1) / 2) / (height - 1);
        int left = (spans[src][0] * (width - 1) + (BOLT_W - 1) / 2) / (BOLT_W - 1);
        int right = (spans[src][1] * (width - 1) + (BOLT_W - 1) / 2) / (BOLT_W - 1);
        lv_draw_fill(layer, &fill, &(lv_area_t){x + left, y + i, x + right, y + i});
    }
}

void mtg_draw_charging_bolt(lv_layer_t *layer, int x, int y, lv_color_t ink)
{
    draw_bolt(layer, x, y, ink, BOLT_W, BOLT_H);
}

static void draw_rating(lv_event_t *event)
{
    lv_obj_t *row = lv_event_get_current_target(event);
    unsigned count = (uintptr_t)lv_event_get_user_data(event);
    lv_area_t bounds;
    lv_obj_get_coords(row, &bounds);
    int x = bounds.x1 + BOLT_INSET;
    int y = bounds.y1 + (lv_area_get_height(&bounds) - SMALL_H) / 2;
    lv_color_t ink = lv_obj_get_style_text_color(row, 0);
    for (unsigned i = 0; i < count; ++i, x += SMALL_W + BOLT_GAP)
        draw_bolt(lv_event_get_layer(event), x, y, ink, SMALL_W, SMALL_H);
}

lv_obj_t *mtg_rated_value_row(lv_obj_t *parent, const char *name, const char *detail, int x, int y,
                              int width, int height, bool selected, unsigned bolts)
{
    // Mirror the strip on the right. Keep the same room in both states,
    // and leave the full gutter empty for an unrated row.
    bolts = LV_MIN(bolts, MAX_BOLTS);
    int strip = (bolts ? bolts : MAX_BOLTS) * (SMALL_W + BOLT_GAP);
    int margin = BOLT_INSET + strip + MTG_SPACE_XS / 2;
    lv_obj_t *row = value_row(parent, name, detail, x, y, width, height, selected, margin);
    if (bolts) {
        bind_color(row, selected ? INK_ON_ACCENT : INK_TEXT, 0);
        lv_obj_add_event_cb(row, draw_rating, LV_EVENT_DRAW_MAIN, (void *)(uintptr_t)bolts);
    }
    return row;
}

static void separate_taps(lv_event_t *event)
{
    // Only the current contact can generate the next Clicked event.
    static bool repeated;
    switch (lv_event_get_code(event)) {
    case LV_EVENT_PRESSED: repeated = false; break;
    case LV_EVENT_SHORT_CLICKED: {
        lv_indev_t *finger = lv_event_get_indev(event);
        repeated = finger && lv_indev_get_short_click_streak(finger) > 1;
        break;
    }
    case LV_EVENT_CLICKED:
        if (repeated) lv_event_stop_processing(event);
        break;
    default: break;
    }
}

void mtg_separate_taps(lv_obj_t *button)
{
    lv_obj_add_event_cb(button, separate_taps, LV_EVENT_ALL, NULL);
}

lv_obj_t *mtg_action(lv_obj_t *parent, const char *text, int x, int y, int width, int height,
                     mtg_action_style_t style, lv_event_cb_t cb, intptr_t value)
{
    lv_obj_t *button = mtg_text_button(parent, text, width, height, style);
    // Dense keys and suggestion rows share the normal palette, font and radius.
    lv_obj_set_size(button, width, height);
    lv_obj_set_pos(button, x, y);
    lv_obj_t *label = lv_obj_get_child(button, 0);
    int inner = width - 2 * MTG_ACTION_PADDING;
    lv_obj_set_width(label, inner);
    fit_action(label, inner, height);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(label);
    if (cb) lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, (void *)value);
    return button;
}

lv_obj_t *mtg_row_action(lv_obj_t *parent, const char *text, int y, mtg_action_slot_t slot,
                         mtg_action_style_t style, lv_event_cb_t cb, intptr_t value)
{
    int width = lv_obj_get_content_width(parent);
    int inset = mtg_action_inset(width);
    int span = width - 2 * inset;
    int half = (span - MTG_ACTION_GAP) / 2;
    int x = slot == MTG_SLOT_RIGHT ? inset + half + MTG_ACTION_GAP : inset;
    int button_width = slot == MTG_SLOT_LEFT ? half : width - inset - x;
    lv_obj_t *button = mtg_action(parent, text, x, y, button_width, MTG_ACTION_HEIGHT, style, cb, value);
    // LVGL expands all four edges. A wider pair gap must never steal taps
    // from the face of an action in the row above or below.
    if (slot != MTG_SLOT_FULL)
        lv_obj_set_ext_click_area(button, LV_MIN(MTG_ACTION_GAP / 2, MTG_ROW_GAP));
    return button;
}

int mtg_action_y(lv_obj_t *parent, unsigned above)
{
    return mtg_footer_y(lv_obj_get_content_height(parent), MTG_ACTION_HEIGHT) - (int)above * MTG_ROW_STEP;
}

lv_obj_t *mtg_footer_action(lv_obj_t *parent, const char *text, mtg_action_slot_t slot,
                            mtg_action_style_t style, lv_event_cb_t cb, intptr_t value)
{
    int y = mtg_action_y(parent, 0);
    return mtg_row_action(parent, text, y, slot, style, cb, value);
}

lv_obj_t *mtg_overlay_action(lv_obj_t *panel, const char *text, mtg_action_slot_t slot,
                             mtg_action_style_t style, bool *painted)
{
    lv_obj_t *button = mtg_footer_action(panel, text, slot, style, NULL, 0);
    mtg_overlay_guard(button, painted);
    mtg_separate_taps(button);
    lv_obj_add_event_cb(button, remember_overlay_tap, LV_EVENT_CLICKED, NULL);
    return button;
}

void mtg_style_step_symbol(lv_obj_t *button)
{
    // Give the previous and next arrows enough weight to match text actions.
    lv_obj_set_style_text_font(lv_obj_get_child(button, 0), mtg_font_face(current_font, MTG_TEXT_EMPHASIS), 0);
}

void mtg_action_keep_amount_visible(lv_obj_t *button, const char *name, const char *amount)
{
    lv_obj_t *label = lv_obj_get_child(button, 0);
    const lv_font_t *font = lv_obj_get_style_text_font(label, 0);
    int width = lv_obj_get_style_width(label, 0);
    lv_point_t size;
    lv_text_get_size(&size, lv_label_get_text(label), font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
    if (size.x <= width) return;

    // The combined caption only overflows at the smallest face. Two lines
    // then fit in a normal touch target, inset from the pill's rounded ends.
    lv_label_set_text(label, name);
    lv_obj_set_width(label, width - 2 * MTG_SPACE_SM);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, -font->line_height / 2);
    lv_obj_t *value = mtg_label_create(button, amount, font);
    lv_obj_align(value, LV_ALIGN_CENTER, 0, font->line_height / 2);
}

static void scroll_list(lv_event_t *event)
{
    lv_obj_t *list = lv_event_get_current_target(event);
    if (lv_event_get_target(event) != list) return;

    // Even without elasticity, one large upward sample can cross the bottom
    // in LVGL 9.6. Discard excess travel now so a reversal moves immediately.
    int32_t y = lv_obj_get_scroll_y(list);
    int32_t end = y + lv_obj_get_scroll_bottom(list);
    int32_t bounded = LV_CLAMP(0, y, LV_MAX(0, end));
    if (bounded != y) {
        lv_obj_scroll_to_y(list, bounded, LV_ANIM_OFF);
        return; // The corrected position emits its own scroll event.
    }

    // LVGL invalidates the viewport after each displacement, including coast.
    lv_area_t area;
    lv_obj_get_coords(list, &area);
    lv_display_t *display = lv_obj_get_display(list);
    if (lv_display_is_invalidation_enabled(display) && lv_obj_area_is_visible(list, &area))
        board_display_present_region(display, &area);
}

lv_obj_t *mtg_action_list(lv_obj_t *parent, int x, int y, int width, int height)
{
    lv_obj_t *list = lv_obj_create(parent);
    lv_obj_remove_style_all(list);
    lv_obj_set_pos(list, x, y);
    lv_obj_set_size(list, width, height);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scroll_elastic(list, false);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    mtg_style_scrollbar(list);
    lv_obj_add_event_cb(list, scroll_list, LV_EVENT_SCROLL, NULL);
    return list;
}

lv_obj_t *mtg_menu_list(lv_obj_t *parent, int top, int bottom)
{
    int width = lv_obj_get_content_width(parent);
    int inset = mtg_action_inset(width);
    return mtg_action_list(parent, inset, top, width - 2 * inset + MTG_LIST_GUTTER, bottom - top);
}

static int menu_width(lv_obj_t *list)
{
    // Menu lists have an explicit pixel width, even before their first layout.
    return lv_obj_get_style_width(list, 0) - MTG_LIST_GUTTER;
}

static lv_obj_t *menu_button(lv_obj_t *list, const char *text, unsigned row, mtg_action_style_t style,
                             lv_event_cb_t cb, intptr_t value)
{
    lv_obj_t *button = mtg_action(list, text, 0, row * MTG_MENU_STEP, menu_width(list),
                                  MTG_MENU_ROW_HEIGHT, style, cb, value);
    lv_obj_set_style_radius(button, MTG_MENU_RADIUS, 0);
    return button;
}

lv_obj_t *mtg_menu_action(lv_obj_t *list, const char *text, unsigned row, lv_event_cb_t cb, intptr_t value)
{
    return menu_button(list, text, row, MTG_ACTION_ACCENT_TEXT, cb, value);
}

lv_obj_t *mtg_menu_value(lv_obj_t *list, const char *name, const char *detail, unsigned row,
                         lv_event_cb_t cb, intptr_t value)
{
    if (!detail || !*detail) return menu_button(list, name, row, MTG_ACTION_PLAIN, cb, value);
    return mtg_value_row(list, name, detail, 0, row * MTG_MENU_STEP, menu_width(list),
                         MTG_MENU_ROW_HEIGHT, false, cb, value);
}

static void draw_scroll_fade(lv_layer_t *layer, lv_area_t area, lv_color_t background,
                             int remaining, bool top)
{
    if (remaining <= 0) return;
    // Shorten the fade as the last row comes into view.
    int height = LV_MIN(remaining, MTG_SPACE_MD);
    if (top) area.y2 = area.y1 + height - 1;
    else area.y1 = area.y2 - height + 1;

    lv_draw_rect_dsc_t fade;
    lv_draw_rect_dsc_init(&fade);
    fade.bg_grad.dir = LV_GRAD_DIR_VER;
    fade.bg_grad.stops[0].color = fade.bg_grad.stops[1].color = background;
    fade.bg_grad.stops[0].opa = top ? LV_OPA_COVER : LV_OPA_TRANSP;
    fade.bg_grad.stops[1].opa = top ? LV_OPA_TRANSP : LV_OPA_COVER;
    lv_draw_rect(layer, &fade, &area);
}

static void draw_scroll_edges(lv_event_t *event)
{
    lv_obj_t *list = lv_event_get_current_target(event);
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_color_t background = lv_obj_get_style_bg_color(lv_obj_get_parent(list), 0);
    lv_area_t area;
    lv_obj_get_coords(list, &area);
    draw_scroll_fade(layer, area, background, lv_obj_get_scroll_top(list), true);
    draw_scroll_fade(layer, area, background, lv_obj_get_scroll_bottom(list), false);
}

void mtg_fade_scroll_edges(lv_obj_t *list)
{
    // Paint after the rows so the fade stays fixed and never intercepts touch.
    lv_obj_add_event_cb(list, draw_scroll_edges, LV_EVENT_DRAW_POST, NULL);
}

bool mtg_action_list_fit(lv_obj_t *list, int content_height)
{
    lv_obj_update_layout(list);
    int height = lv_obj_get_height(list);
    bool scroll = content_height > height;
    if (!scroll) {
        lv_obj_set_y(list, lv_obj_get_y(list) + (height - content_height) / 2);
        lv_obj_set_height(list, content_height);
    }
    lv_obj_set_scrollable(list, scroll);
    lv_obj_set_clickable(list, scroll);
    return scroll;
}

void mtg_style_keyboard_keys(lv_obj_t *parent, unsigned first)
{
    lv_obj_update_layout(parent);
    unsigned end = lv_obj_get_child_count(parent);
    // The 88 and 136 faces omit letters. Their shorter line boxes also make
    // line height an unreliable way to compare sizes in a mixed grid.
    unsigned px = 136;
    for (unsigned i = first; i < end; ++i) {
        lv_obj_t *label = lv_obj_get_child(lv_obj_get_child(parent, i), 0);
        const char *text = lv_label_get_text(label);
        if (strlen(text) == 1 && (*text < '0' || *text > '9')) {
            px = 80;
            break;
        }
    }
    for (unsigned i = first; i < end; ++i) {
        lv_obj_t *button = lv_obj_get_child(parent, i);
        lv_obj_t *label = lv_obj_get_child(button, 0);
        lv_obj_set_style_radius(button, MTG_KEY_RADIUS, 0);
        const char *text = lv_label_get_text(label);
        if (strlen(text) != 1) continue; // Named controls keep the standard action font.
        int width = lv_obj_get_width(button) - 2 * MTG_KEY_GLYPH_INSET;
        int height = lv_obj_get_height(button) - 2 * MTG_KEY_GLYPH_INSET;
        px = fit_size(current_font, text, width, height, px, NULL);
        lv_obj_set_width(label, width);
    }
    const lv_font_t *shared = mtg_font_face(current_font, px);
    for (unsigned i = first; i < end; ++i) {
        lv_obj_t *label = lv_obj_get_child(lv_obj_get_child(parent, i), 0);
        if (strlen(lv_label_get_text(label)) == 1) lv_obj_set_style_text_font(label, shared, 0);
    }
}
