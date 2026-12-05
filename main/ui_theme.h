#pragma once
#include "lvgl.h"
#include "ui_palette.h"
#include "fonts/font_faces.h"
#include <stdbool.h>

enum {
    MTG_SCREEN_SIZE = 480,
    MTG_DISPLAY_CORNER_RADIUS = 66, // 2.16-inch Waveshare rounded-square panel
    MTG_SPACE_XS = 8,
    MTG_SPACE_SM = 16,
    MTG_SPACE_MD = 24,
    MTG_SPACE_LG = 40,
    MTG_BUTTON_RADIUS = 28,
    MTG_MIN_TOUCH = 56,
    MTG_PRIMARY_TOUCH_HEIGHT = 112,
    MTG_ICON_SIZE = 44,
    MTG_ICON_STROKE = 6,
    MTG_COUNT_WIDTH = MTG_SCREEN_SIZE - 2 * MTG_SPACE_LG,
    MTG_FOOTER_INSET = MTG_SPACE_MD,
    MTG_PAGE_TITLE_BOTTOM = MTG_SPACE_MD + MTG_MIN_TOUCH,
};

LV_FONT_DECLARE(mtg_font_16);
LV_FONT_DECLARE(mtg_font_24);
LV_FONT_DECLARE(mtg_font_32);
LV_FONT_DECLARE(mtg_font_40);
LV_FONT_DECLARE(mtg_font_48);
LV_FONT_DECLARE(mtg_font_64);
LV_FONT_DECLARE(mtg_font_80);
LV_FONT_DECLARE(mtg_font_88);
LV_FONT_DECLARE(mtg_font_136);

#define MTG_FONT_BODY    (&mtg_font_24)
#define MTG_FONT_HEADING (&mtg_font_32)
#define MTG_FONT_VALUE   (mtg_font_face(mtg_font_current(), 88))
#define MTG_FONT_VALUE_SMALL (&mtg_font_48)

void mtg_font_select(uint8_t id);
uint8_t mtg_font_current(void);
void mtg_theme_select(mtg_theme_id_t id);
// Snapshot colors for a settings page. MTG_THEME_INVALID resumes live styles.
void mtg_theme_preview(mtg_theme_id_t id);
void mtg_style_on_accent(lv_obj_t *label);
mtg_theme_id_t mtg_theme_current(void);
mtg_palette_t mtg_palette(void);
lv_obj_t *mtg_edit_button_create(lv_obj_t *parent);
// Skip painting behind a rectangle whose custom drawing or children cover every pixel.
void mtg_mark_opaque_rect(lv_obj_t *obj);
void mtg_style_section(lv_obj_t *panel, bool expanded, bool divider);
void mtg_style_scrollbar(lv_obj_t *list);
// Vertically center short lists and allow longer ones to scroll in their bounds.
lv_obj_t *mtg_action_list(lv_obj_t *parent, int x, int y, int width, int height);
// Blend clipped rows into the page at each edge with more content to scroll to.
void mtg_fade_scroll_edges(lv_obj_t *list);
bool mtg_action_list_fit(lv_obj_t *list, int content_height);
lv_obj_t *mtg_progress_bar(lv_obj_t *parent, int y);
void mtg_style_brightness_slider(lv_obj_t *slider);
lv_obj_t *mtg_divider_create(lv_obj_t *parent, int width);
void mtg_style_overlay_label(lv_obj_t *label);
// Use the full floor bounds in both the tray and its cropped, opaque piece preview.
void mtg_draw_tray_floor(lv_layer_t *layer, const lv_area_t *floor);
void mtg_draw_tray(lv_layer_t *layer, const lv_area_t *opening, const lv_area_t *floor, bool top_divider);
void mtg_button_disable(lv_obj_t *button);
void mtg_style_screen(lv_obj_t *screen);
lv_obj_t *mtg_screen_create(void);
// Create or clear a full-screen modal without unloading the underlying page.
// Keep the paint flag alive for the panel lifetime. Guard each actionable
// button against a press that still belongs to the preceding frame.
lv_obj_t *mtg_overlay_prepare(lv_obj_t *panel, bool *painted);
void mtg_overlay_guard(lv_obj_t *button, bool *painted);
// Reuse the draw-before-press guard for a changing action outside a modal.
// Keep its flag alive for the lifetime of the button.
void mtg_guard_until_drawn(lv_obj_t *button, bool *painted);
bool mtg_input_pressed(void);
lv_obj_t *mtg_label_create(lv_obj_t *parent, const char *text, const lv_font_t *font);
lv_obj_t *mtg_button_create(lv_obj_t *parent, int32_t width, int32_t height, bool primary);
typedef enum { MTG_ACTION_PLAIN, MTG_ACTION_PRIMARY, MTG_ACTION_ACCENT_TEXT, MTG_ACTION_ABILITY } mtg_action_style_t;
lv_obj_t *mtg_text_button(lv_obj_t *parent, const char *text, int32_t width, int32_t height, mtg_action_style_t style);
lv_obj_t *mtg_sign_button(lv_obj_t *parent, bool plus, int32_t width, int32_t height, bool primary);
// Single-line fit inside the available content box. max_px is nominal font size
// (0 = uncapped). If even the smallest face overflows, the label can scroll.
const lv_font_t *mtg_fit_font(const char *text, int32_t width, int32_t height, unsigned max_px);
const lv_font_t *mtg_value_font(const char *text, int32_t width);

enum {
    MTG_KEY_MARGIN = 20, MTG_KEY_GAP = 4, MTG_KEY_TOP = 184,
    MTG_KEY_GLYPH_INSET = 2
};

static inline int mtg_footer_y(int page_height, int button_height)
{
    return page_height - MTG_FOOTER_INSET - button_height;
}

lv_obj_t *mtg_caption(lv_obj_t *parent, const char *text, const lv_font_t *font,
                      int x, int y, int width);
// Fit and vertically center text, including explicit line breaks, within a fixed rectangle.
typedef struct {
    lv_obj_t *label;
    int left, top, width, height;
    unsigned max_px;
} mtg_label_box_t;

mtg_label_box_t mtg_label_box(lv_obj_t *parent, int x, int y, int width, int height, unsigned max_px);
void mtg_label_box_set_text(const mtg_label_box_t *box, const char *text);
void mtg_label_box_refit(const mtg_label_box_t *box);
void mtg_label_box_set_family_text(const mtg_label_box_t *box, const char *text, uint8_t id);
void mtg_refit_actions(lv_obj_t *page);
// Center three fitted P/T pairs vertically with equal gaps between the visible numerals.
void mtg_center_stat_rows(const mtg_label_box_t rows[3]);

typedef enum {
    MTG_SECTION_TITLE, MTG_SECTION_NAME, MTG_SECTION_NUMBER, MTG_SECTION_SUMMARY,
    MTG_HEADING, MTG_CAPTION
} mtg_text_role_t;

// Apply the shared role before fitting text. The section supplies its layout,
// and the theme supplies the color, alignment and font-size rules.
void mtg_label_box_style(mtg_label_box_t *box, mtg_text_role_t role, bool expanded);

mtg_label_box_t mtg_page_caption(lv_obj_t *parent, int y, int height, mtg_text_role_t role,
                                 const char *text);
// A status page leaves room for context below the heading and a note above the footer.
void mtg_status_message(lv_obj_t *parent, const char *title, const char *body);
mtg_label_box_t mtg_dialog_message(lv_obj_t *parent, const char *text);
lv_obj_t *mtg_page_heading(lv_obj_t *parent, const char *text);

// An empty value leaves its title centered across the two stacked boxes.
typedef struct {
    mtg_label_box_t title, value;
} mtg_titled_value_t;

void mtg_titled_value_set_text(const mtg_titled_value_t *boxes, const char *title, const char *value);

// Two-line settings and preset controls share the same sizing and selected ink.
lv_obj_t *mtg_value_row(lv_obj_t *parent, const char *name, const char *detail, int x, int y,
                        int width, int height, bool selected, lv_event_cb_t cb, intptr_t arg);
// Rated rows reserve matching margins even for zero bolts. The rating is decorative.
lv_obj_t *mtg_rated_value_row(lv_obj_t *parent, const char *name, const char *detail, int x, int y,
                              int width, int height, bool selected, unsigned bolts);
void mtg_draw_charging_bolt(lv_layer_t *layer, int x, int y, lv_color_t ink);
// Keep a rapid repeat from accepting a different action that replaced a button.
void mtg_separate_taps(lv_obj_t *button);
lv_obj_t *mtg_action(lv_obj_t *parent, const char *text, int x, int y, int width, int height,
                     mtg_action_style_t style, lv_event_cb_t cb, intptr_t value);
// A lone action fills the same span as a pair, including on narrower editors.
typedef enum { MTG_SLOT_FULL, MTG_SLOT_LEFT, MTG_SLOT_RIGHT } mtg_action_slot_t;
static inline int mtg_action_inset(int width)
{
    return LV_MIN(width / 12, MTG_SPACE_LG);
}
lv_obj_t *mtg_row_action(lv_obj_t *parent, const char *text, int y, mtg_action_slot_t slot,
                         mtg_action_style_t style, lv_event_cb_t cb, intptr_t value);
lv_obj_t *mtg_footer_action(lv_obj_t *parent, const char *text, mtg_action_slot_t slot,
                            mtg_action_style_t style, lv_event_cb_t cb, intptr_t value);
void mtg_style_step_symbol(lv_obj_t *button);
// For a combined action label that overflows even at the minimum font,
// scroll just the name and keep its amount centered on a separate line.
void mtg_action_keep_amount_visible(lv_obj_t *button, mtg_action_style_t style,
                                    const char *name, const char *amount);
// Paired footer buttons have an MTG_SPACE_SM gap. Allow edge drift but require
// the pointer to lift over the same action where the press began.
void mtg_guard_action_pair(lv_obj_t *left, lv_obj_t *right);

// Fit all single-character keys in the newly created grid to one common face.
void mtg_style_keyboard_keys(lv_obj_t *parent, unsigned first);
