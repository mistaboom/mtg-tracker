#pragma once
#include "lvgl.h"
#include "ui_palette.h"
#include "fonts/font_faces.h"
#include <stdbool.h>

// Start with the common scale. Component defaults below inherit from it.
// Keep input thresholds, panel geometry and artwork independent of menu spacing.
enum {
    MTG_SCREEN_SIZE = 480,
    MTG_DISPLAY_CORNER_RADIUS = 66, // Physical Waveshare panel
    MTG_SPACE_XS = 8, MTG_SPACE_SM = 16, MTG_SPACE_MD = 24, MTG_SPACE_LG = 40,
    MTG_HAIRLINE_WIDTH = 1, MTG_LINE_WIDTH = 2,
    MTG_BUTTON_RADIUS = 28,
    MTG_MIN_TOUCH = 56,

    MTG_TEXT_SMALL = 16, MTG_TEXT_BODY = 24, MTG_TEXT_TITLE = 32,
    MTG_TEXT_EMPHASIS = 40, MTG_TEXT_DISPLAY = 64,
    MTG_ACTION_TEXT = MTG_TEXT_BODY,
    MTG_ACTION_RADIUS = MTG_BUTTON_RADIUS,
    MTG_ABILITY_RADIUS = MTG_ACTION_RADIUS,
    MTG_KEY_RADIUS = MTG_ACTION_RADIUS,
    MTG_MENU_RADIUS = MTG_BUTTON_RADIUS,
    MTG_ROW_TEXT_INSET = MTG_SPACE_SM,
    MTG_ACTION_PADDING = MTG_SPACE_XS / 2,

    MTG_PAGE_INSET = MTG_SPACE_LG,
    MTG_COUNT_WIDTH = MTG_SCREEN_SIZE - 2 * MTG_PAGE_INSET,
    MTG_ACTION_HEIGHT = MTG_MIN_TOUCH,
    MTG_ACTION_GAP = MTG_SPACE_SM,
    MTG_FOOTER_INSET = MTG_SPACE_MD,
    MTG_ROW_GAP = MTG_SPACE_XS,
    MTG_ROW_STEP = MTG_ACTION_HEIGHT + MTG_ROW_GAP,
    MTG_TITLE_TOP = MTG_SPACE_MD,
    MTG_TITLE_HEIGHT = 56,
    MTG_PAGE_TITLE_BOTTOM = MTG_TITLE_TOP + MTG_TITLE_HEIGHT,
    MTG_STATUS_HEIGHT = MTG_TITLE_HEIGHT, MTG_CAPTION_HEIGHT = 40,
    MTG_STATUS_TOP = MTG_PAGE_TITLE_BOTTOM + MTG_CAPTION_HEIGHT,
    MTG_NOTE_HEIGHT = MTG_SPACE_MD,
    MTG_LIST_TOP = MTG_PAGE_TITLE_BOTTOM + MTG_SPACE_SM,
    MTG_LIST_GUTTER = MTG_SPACE_XS,
    MTG_MENU_ROW_HEIGHT = MTG_ACTION_HEIGHT + MTG_SPACE_XS,
    MTG_MENU_STEP = MTG_MENU_ROW_HEIGHT + MTG_ROW_GAP,

    MTG_SLIDER_HEIGHT = MTG_SPACE_SM,
    MTG_PROGRESS_HEIGHT = 12,

    MTG_KEY_MARGIN = MTG_PAGE_INSET / 2,
    MTG_KEY_GAP = MTG_SPACE_XS / 2,
    MTG_KEY_GLYPH_INSET = MTG_KEY_GAP / 2,
    MTG_KEY_FOOTER_GAP = MTG_ROW_GAP,
    MTG_KEY_CONTENT_TOP = MTG_PAGE_TITLE_BOTTOM + MTG_KEY_GAP,

    // Play sections share page margins and row spacing. The selected panel
    // gets extra height independently of the size of its edit control.
    MTG_SECTION_EXTRA_HEIGHT = 56,
    MTG_SECTION_EDGE = MTG_SPACE_MD,
    MTG_SECTION_PADDING = MTG_SPACE_XS,
    MTG_EDIT_SIZE = MTG_MIN_TOUCH,
    // Leave 296 px for a double-digit pair at 88 px on the 480 px panel.
    MTG_EDIT_PILL_WIDTH = 148,
    MTG_EDIT_PILL_GAP = MTG_SPACE_XS,
    MTG_EDIT_INSET = MTG_SPACE_SM,
    MTG_EDIT_GAP = MTG_SPACE_SM,

    // The tray and the label backing use identical wall ink. Neither the
    // wall lettering nor its curvature is determined by touch target size.
    MTG_TRAY_FLOOR_NUMERATOR = 2, MTG_TRAY_FLOOR_DENOMINATOR = 3,
    MTG_TRAY_TITLE_LINE_HEIGHT = 56,
    MTG_TRAY_TITLE_RADIUS = 16,
    MTG_TRAY_TITLE_INSET = MTG_SPACE_XS,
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

#define MTG_FONT_BODY    (mtg_font_face(mtg_font_current(), MTG_TEXT_BODY))
#define MTG_FONT_VALUE   (mtg_font_face(mtg_font_current(), 88))

void mtg_font_select(uint8_t id);
uint8_t mtg_font_current(void);
void mtg_theme_select(mtg_theme_id_t id);
// Snapshot colors for a settings page. MTG_THEME_INVALID resumes live styles.
void mtg_theme_preview(mtg_theme_id_t id);
mtg_theme_id_t mtg_theme_current(void);
mtg_palette_t mtg_palette(void);
lv_obj_t *mtg_edit_button_create(lv_obj_t *parent);
// Skip painting behind a rectangle whose custom drawing or children cover every pixel.
void mtg_mark_opaque_rect(lv_obj_t *obj);
void mtg_style_section(lv_obj_t *panel, bool expanded, bool divider);
// Slide effect for the expanded panel. A distance of zero restores its normal fill.
void mtg_fade_section(int32_t distance, int32_t width);
// Use these builders for new scrolling lists. Both stop at content limits,
// follow reversals immediately, keep momentum and present the moving viewport together.
lv_obj_t *mtg_action_list(lv_obj_t *parent, int x, int y, int width, int height);
// Wraps mtg_action_list with standard margins and a scrollbar gutter. Bottom is exclusive.
lv_obj_t *mtg_menu_list(lv_obj_t *parent, int top, int bottom);
lv_obj_t *mtg_menu_action(lv_obj_t *list, const char *text, unsigned row, lv_event_cb_t cb, intptr_t value);
// Keep the name in normal text even when there is no accent detail underneath.
lv_obj_t *mtg_menu_value(lv_obj_t *list, const char *name, const char *detail, unsigned row,
                         lv_event_cb_t cb, intptr_t value);
// Blend clipped rows into the page at each edge with more content to scroll to.
void mtg_fade_scroll_edges(lv_obj_t *list);
// Vertically center short lists and allow longer ones to scroll in their bounds.
bool mtg_action_list_fit(lv_obj_t *list, int content_height);
lv_obj_t *mtg_progress_bar(lv_obj_t *parent, int y);
void mtg_style_brightness_slider(lv_obj_t *slider);
lv_obj_t *mtg_divider_create(lv_obj_t *parent, int width);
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
// Reuse the draw-before-press guard for a changing action outside a modal.
// Keep its flag alive for the lifetime of the button.
void mtg_guard_until_drawn(lv_obj_t *button, bool *painted);
bool mtg_input_pressed(void);
typedef enum { MTG_ACTION_PLAIN, MTG_ACTION_PRIMARY, MTG_ACTION_ACCENT_TEXT, MTG_ACTION_ABILITY } mtg_action_style_t;


static inline int mtg_footer_y(int page_height, int button_height)
{
    return page_height - MTG_FOOTER_INSET - button_height;
}

// Fit and vertically center text, including explicit line breaks, within a fixed rectangle.
typedef struct {
    lv_obj_t *label;
    int left, top, width, height;
    unsigned max_px;
} mtg_label_box_t;

// The entire pill handles input. The right-hand icon stays aligned with a collapsed pencil.
lv_obj_t *mtg_edit_pill(lv_obj_t *parent, int x, int y, bool counter, mtg_label_box_t *value);

void mtg_label_box_set_text(const mtg_label_box_t *box, const char *text);
void mtg_label_box_refit(const mtg_label_box_t *box);
void mtg_refit_actions(lv_obj_t *page);

typedef enum {
    MTG_SECTION_TITLE, MTG_SECTION_NAME, MTG_SECTION_NUMBER, MTG_SECTION_SUMMARY,
    MTG_HEADING, MTG_CAPTION, MTG_NOTE, MTG_HINT, MTG_VALUE, MTG_ROW_DETAIL,
    MTG_FEATURE_NUMBER, MTG_TRAY_TITLE, MTG_STAT_DETAIL
} mtg_text_role_t;

// Every box gets its ink, alignment and type scale from a role. Use an
// empty box for changing values, or supply the initial text in one call.
mtg_label_box_t mtg_label_box(lv_obj_t *parent, int x, int y, int width, int height,
                              mtg_text_role_t role, bool expanded);
mtg_label_box_t mtg_role_box(lv_obj_t *parent, const char *text, int x, int y, int width,
                             int height, mtg_text_role_t role, bool expanded);
mtg_label_box_t mtg_page_title(lv_obj_t *parent, const char *text);
mtg_label_box_t mtg_page_caption(lv_obj_t *parent, int y, int height, mtg_text_role_t role,
                                 const char *text);
// A status page leaves room for context below the heading and a note above the footer.
void mtg_status_message(lv_obj_t *parent, const char *title, const char *body);
mtg_label_box_t mtg_dialog_message(lv_obj_t *parent, const char *text);
mtg_label_box_t mtg_notice(lv_obj_t *parent, const char *text, lv_event_cb_t close);
lv_obj_t *mtg_page_heading(lv_obj_t *parent, const char *text);

// An empty value leaves its title centered across the two stacked boxes.
typedef struct {
    mtg_label_box_t title, value;
} mtg_titled_value_t;

void mtg_titled_value_set_text(const mtg_titled_value_t *boxes, const char *title, const char *value);

// Two-line settings and preset controls share the same sizing and selected ink.
lv_obj_t *mtg_value_row(lv_obj_t *parent, const char *name, const char *detail, int x, int y,
                        int width, int height, bool selected, lv_event_cb_t cb, intptr_t arg);
// Show both samples in the candidate family. The rest of the page keeps the saved font.
lv_obj_t *mtg_font_row(lv_obj_t *parent, uint8_t id, int width, int y, bool selected);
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
    return LV_MIN(width, MTG_SCREEN_SIZE) * MTG_PAGE_INSET / MTG_SCREEN_SIZE;
}
// Row zero sits at the bottom. Stack additional actions above it.
int mtg_action_y(lv_obj_t *parent, unsigned above);
void mtg_action_set_text(lv_obj_t *button, const char *text);
// Let the surface behind a button receive presses in gaps and rounded corners.
void mtg_action_press_on_face(lv_obj_t *button);
// Leave and Save retain their geometry, event handlers and any press guards.
void mtg_edit_actions_update(lv_obj_t *leave, lv_obj_t *save, bool dirty);
lv_obj_t *mtg_overlay_action(lv_obj_t *panel, const char *text, mtg_action_slot_t slot,
                             mtg_action_style_t style, bool *painted);
lv_obj_t *mtg_row_action(lv_obj_t *parent, const char *text, int y, mtg_action_slot_t slot,
                         mtg_action_style_t style, lv_event_cb_t cb, intptr_t value);
lv_obj_t *mtg_footer_action(lv_obj_t *parent, const char *text, mtg_action_slot_t slot,
                            mtg_action_style_t style, lv_event_cb_t cb, intptr_t value);
void mtg_style_step_symbol(lv_obj_t *button);
// For a combined action label that overflows even at the minimum font,
// scroll just the name and keep its amount centered on a separate line.
void mtg_action_keep_amount_visible(lv_obj_t *button, const char *name, const char *amount);
// Fit all single-character keys in the newly created grid to one common face.
void mtg_style_keyboard_keys(lv_obj_t *parent, unsigned first);
