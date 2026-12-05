#include "dice_screen.h"
#include "board_display.h"
#include "board_motion.h"
#include "dice_motion.h"
#include "dice_render.h"
#include "page_slide.h"
#include "play_gesture.h"
#include "ui_theme.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    lv_obj_t *card;
    lv_obj_t *preview;
    mtg_theme_id_t preview_theme;
    bool at_rest;
    int32_t preview_side;
    lv_area_t last_bounds; // Relative to the center of this card.
    dice_roll_t roll;
    dice_pose_t pose;
} picker_item_t;

static picker_item_t items[DICE_COUNT];
static unsigned selected;
static lv_obj_t *picker, *roll_error;
static mtg_label_box_t title, error_caption;
static mtg_label_box_t quick_title, quick_result;
static unsigned quick_count;
// Short swipes should still pick the next die when page spacing changes.
enum { PICKER_SWIPE_PX = 24 };
static int32_t pitch, floor_side, drag_start;
static dice_random_fn random_word;
static dice_motion_t motion;
static lv_timer_t *motion_timer;
static bool covered, loaded, motion_enabled = true;

static lv_area_t centered_square(const lv_area_t *outer, int32_t side)
{
    lv_area_t square = {0, 0, side - 1, side - 1};
    lv_area_align(outer, &square, LV_ALIGN_CENTER, 0, 0);
    return square;
}

static void paint_preview(picker_item_t *item)
{
    if (!item->preview) return;
    lv_draw_buf_t *buf = lv_canvas_get_draw_buf(item->preview);
    lv_area_t bitmap = {0, 0, buf->header.w - 1, buf->header.h - 1};
    lv_area_t tray = centered_square(&bitmap, floor_side);
    lv_layer_t layer;
    // The source pointer stays the same when a roll or palette changes its pixels.
    lv_image_cache_drop(buf);
    lv_canvas_init_layer(item->preview, &layer);
    // The opaque preview crops the same gradient at the same position as a live piece.
    mtg_draw_tray_floor(&layer, &tray);
    dice_render_draw(&layer, &tray, item->roll.shape, &item->pose);
    lv_canvas_finish_layer(item->preview, &layer);
    item->preview_theme = mtg_theme_current();
}

static void free_preview(lv_event_t *event)
{
    lv_obj_t *canvas = lv_event_get_target(event);
    lv_image_cache_drop(lv_canvas_get_draw_buf(canvas));
    free(lv_event_get_user_data(event));
}

static lv_obj_t *create_preview(picker_item_t *item)
{
    int32_t side = item->preview_side;
    lv_color_format_t format = lv_display_get_color_format(lv_obj_get_display(item->card));
    // ESP-IDF puts these large allocations in PSRAM. A missing preview falls
    // back to the same live renderer used during a toss.
    void *pixels = malloc(lv_draw_buf_width_to_stride(side, format) * side);
    if (!pixels) return NULL;
    lv_obj_t *canvas = lv_canvas_create(item->card);
    if (!canvas || !lv_obj_add_event_cb(canvas, free_preview, LV_EVENT_DELETE, pixels)) {
        if (canvas) lv_obj_delete(canvas);
        free(pixels);
        return NULL;
    }
    lv_obj_set_hidden(canvas, true);
    lv_canvas_set_buffer(canvas, pixels, side, side, format);
    return canvas;
}

// Build the previews on LVGL's drawing task after startup. The ESP-IDF
// application entry task has a smaller stack than the normal renderer.
static void prepare_previews(void *target)
{
    lv_obj_t *list = target;
    lv_obj_update_layout(list);
    for (unsigned i = 0; i < DICE_COUNT; ++i) {
        picker_item_t *item = &items[i];
        item->preview = create_preview(item);
        if (item->at_rest) paint_preview(item);
    }
}

static void draw_item(lv_event_t *event)
{
    picker_item_t *item = lv_event_get_user_data(event);
    lv_area_t page;
    lv_obj_get_coords(item->card, &page);
    lv_area_t floor = centered_square(&page, floor_side);
    lv_layer_t *layer = lv_event_get_layer(event);
    bool shared_edge = item != &items[0] && lv_obj_get_scroll_y(picker) % pitch != 0;
    mtg_draw_tray(layer, &page, &floor, shared_edge);
    if (item->at_rest && item->preview && item->preview_theme == mtg_theme_current()) {
        lv_draw_buf_t *buf = lv_canvas_get_draw_buf(item->preview);
        lv_area_t bounds = centered_square(&floor, buf->header.w);
        lv_draw_image_dsc_t image;
        lv_draw_image_dsc_init(&image);
        image.src = buf;
        lv_draw_image(layer, &image, &bounds);
    } else {
        // A full-page swipe draws multiple strips. Skip mesh projection and
        // lettering if this strip cannot contain any ink from the current pose.
        lv_area_t bounds = item->last_bounds;
        lv_area_move(&bounds, page.x1 + lv_area_get_width(&page) / 2,
                     page.y1 + lv_area_get_height(&page) / 2);
        const lv_area_t *strip = &layer->buf_area;
        if (bounds.x2 < strip->x1 || bounds.x1 > strip->x2 ||
            bounds.y2 < strip->y1 || bounds.y1 > strip->y2) return;
        dice_render_draw(layer, &floor, item->roll.shape, &item->pose);
    }
}

static lv_area_t piece_bounds(const picker_item_t *item)
{
    dice_vec2_t low, high;
    dice_projected_extents(item->roll.shape, &item->pose.rotation, &low, &high);
    float scale = floor_side / DICE_TRAY_SIDE;
    int32_t pad = dice_outline_width(scale) + 2; // Stroke, antialiasing and pixel rounding.
    return (lv_area_t){
        (int32_t)floorf(scale * (item->pose.x + low.x)) - pad,
        (int32_t)floorf(scale * (item->pose.y + low.y)) - pad,
        (int32_t)ceilf(scale * (item->pose.x + high.x)) + pad,
        (int32_t)ceilf(scale * (item->pose.y + high.y)) + pad,
    };
}

static void pose_changed(picker_item_t *item, bool resting)
{
    // During a horizontal swipe a sensor update can move a piece entirely
    // outside the exposed part of its cached tray. It may reappear on reversal.
    page_slide_invalidate_page(lv_obj_get_screen(item->card));
    if (resting && !item->at_rest) paint_preview(item);
    item->at_rest = resting;
    lv_area_t page;
    lv_obj_get_coords(item->card, &page);
    int32_t cx = page.x1 + lv_area_get_width(&page) / 2;
    int32_t cy = page.y1 + lv_area_get_height(&page) / 2;
    // Keep the footprint tight even for a coin seen edge-on.
    lv_area_t previous = item->last_bounds;
    lv_area_move(&previous, cx, cy);
    item->last_bounds = piece_bounds(item);
    lv_area_t bounds = item->last_bounds;
    lv_area_move(&bounds, cx, cy);
    board_display_present_motion(item->card, &previous, &bounds);
}

static void advance_toss(void *target, int32_t elapsed_ms)
{
    picker_item_t *item = target;
    bool resting = elapsed_ms >= DICE_ROLL_DURATION_MS;
    if (resting && item->at_rest) return;
    item->pose = dice_roll_pose(&item->roll, elapsed_ms);
    pose_changed(item, resting);
}

static void park_item(void)
{
    picker_item_t *item = &items[selected];
    lv_anim_delete(item, advance_toss);
    if (roll_error) lv_obj_set_hidden(roll_error, true);
    dice_motion_reset(&motion);
    advance_toss(item, DICE_ROLL_DURATION_MS);
}

static bool pointer_down(void)
{
    for (lv_indev_t *input = lv_indev_get_next(NULL); input; input = lv_indev_get_next(input)) {
        if (lv_indev_get_type(input) == LV_INDEV_TYPE_POINTER &&
            lv_indev_get_state(input) == LV_INDEV_STATE_PRESSED) return true;
    }
    return false;
}

static void toss(lv_event_t *event);

static void show_roll_error(picker_item_t *item)
{
    if (!roll_error) {
        // A single footer is shared by the seven cards. Keep the previous
        // landed face visible in the middle, with normal picker gestures.
        int width = lv_obj_get_width(item->card);
        int left = (width - floor_side) / 2;
        int y = mtg_footer_y(pitch, MTG_ACTION_HEIGHT);
        int button_width = floor_side / 3;
        roll_error = lv_obj_create(item->card);
        lv_obj_remove_style_all(roll_error);
        lv_obj_set_clickable(roll_error, false);
        lv_obj_set_scrollable(roll_error, false);
        lv_obj_set_size(roll_error, floor_side, MTG_ACTION_HEIGHT);
        lv_obj_set_pos(roll_error, left, y);
        error_caption = mtg_role_box(roll_error, "Couldn't roll", 0, 0,
                                     floor_side - MTG_ACTION_GAP - button_width, MTG_ACTION_HEIGHT,
                                     MTG_HEADING, false);
        lv_obj_t *retry = mtg_action(roll_error, "Retry", floor_side - button_width, 0,
                                     button_width, MTG_ACTION_HEIGHT, MTG_ACTION_PRIMARY, NULL, 0);
        play_gesture_on(retry, PLAY_INPUT_TAP, toss, 0);
    } else if (lv_obj_get_parent(roll_error) != item->card) {
        lv_obj_set_parent(roll_error, item->card);
    }
    lv_obj_set_hidden(roll_error, false);
}

static void update_motion(lv_timer_t *timer)
{
    (void)timer;
    picker_item_t *item = &items[selected];
    // After a theme change the first frame can draw the piece directly. Cache
    // its new colors once visible, preserving the die, pose and scroll position.
    if (item->at_rest && item->preview && item->preview_theme != mtg_theme_current())
        paint_preview(item);
    bool tap_animating = lv_anim_get(item, advance_toss) != NULL;
    bool picking = lv_obj_is_scrolling(picker) || (!dice_motion_busy(&motion) && pointer_down());
    bool changed = false;
    if (picking && !tap_animating && motion.have_sample) {
        dice_motion_reset(&motion);
        if (!item->at_rest) {
            item->pose = dice_roll_pose(&item->roll, DICE_ROLL_DURATION_MS);
            changed = true;
        }
    }
    // Drain samples during a touch or momentum scroll. They belong to the picker.
    board_motion_sample_t sample;
    while (board_motion_read(&sample)) {
        if (covered || tap_animating || picking) continue;
        dice_vec3_t acceleration = {sample.x_g, sample.y_g, sample.z_g};
        dice_vec3_t gyro = {sample.gyro_x_rad_s, sample.gyro_y_rad_s, sample.gyro_z_rad_s};
        if (dice_motion_sample(&motion, &item->roll, sample.time_ms, acceleration, gyro,
                               random_word, &item->pose)) changed = true;
    }
    if (!tap_animating && !picking &&
        dice_motion_tick(&motion, &item->roll, board_motion_now_ms(), &item->pose)) changed = true;
    if (changed) {
        bool failed = motion.phase == DICE_MOTION_ROLL_FAILED;
        bool resting = failed || motion.phase == DICE_MOTION_WAIT_QUIET || motion.phase == DICE_MOTION_ARMED;
        pose_changed(item, resting);
        if (failed) show_roll_error(item);
    }
}

static void toss(lv_event_t *event)
{
    picker_item_t *item = &items[selected];
    picker_item_t *tapped = lv_event_get_user_data(event); // NULL for the shared Retry button.
    if (motion.phase == DICE_MOTION_ROLL_FAILED) {
        if (tapped) return; // Only Retry requests another draw after a failure.
    } else if (tapped != item) {
        return;
    }
    if (lv_obj_is_scrolling(picker) || lv_anim_get(item, advance_toss) || dice_motion_busy(&motion)) return;
    dice_motion_reset(&motion);
    if (!dice_roll_start(&item->roll, random_word)) {
        motion.phase = DICE_MOTION_ROLL_FAILED;
        advance_toss(item, DICE_ROLL_DURATION_MS);
        show_roll_error(item);
        return;
    }
    if (roll_error) lv_obj_set_hidden(roll_error, true);
    item->at_rest = false;
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, item);
    lv_anim_set_exec_cb(&anim, advance_toss);
    lv_anim_set_values(&anim, 0, DICE_ROLL_DURATION_MS);
    lv_anim_set_duration(&anim, DICE_ROLL_DURATION_MS);
    if (!lv_anim_start(&anim)) advance_toss(item, DICE_ROLL_DURATION_MS);
}

static unsigned nearest_item(int32_t scroll_y)
{
    return (unsigned)LV_CLAMP(0, (scroll_y + pitch / 2) / pitch, DICE_COUNT - 1);
}

static void show_title(void)
{
    const char *name = dice_catalog[selected].label;
    size_t length = strlen(name);
    char stacked[2 * length + 1];
    char *out = stacked;
    for (size_t i = 0; i < length; ++i) {
        if (i) *out++ = '\n';
        *out++ = name[i];
    }
    *out = '\0';

    // Give each upright glyph the vertical room of the original single-line heading.
    mtg_label_box_t column = title;
    column.height = LV_MIN(title.height, (int32_t)length * MTG_TRAY_TITLE_LINE_HEIGHT);
    column.top = (pitch - column.height) / 2;
    mtg_label_box_set_text(&column, stacked);
}

void dice_screen_refit(void)
{
    // Keep the selected card, pose, gesture and cached artwork intact.
    show_title();
    if (roll_error) {
        mtg_label_box_refit(&error_caption);
        mtg_refit_actions(roll_error);
    }
    if (quick_title.label) {
        mtg_label_box_refit(&quick_title);
        mtg_label_box_refit(&quick_result);
        mtg_refit_actions(lv_obj_get_screen(quick_title.label));
    }
}

static void quick_roll(lv_event_t *event)
{
    unsigned kind = (uintptr_t)lv_event_get_user_data(event);
    picker_item_t *item = &items[kind];
    if (!dice_roll_start(&item->roll, random_word)) {
        mtg_label_box_set_text(&quick_title, "Couldn't roll");
        mtg_label_box_set_text(&quick_result, "Try again");
        return;
    }

    // The tray is unloaded. Select its card and refresh its cached artwork
    // from the same draw without starting an animation or the motion sensor.
    lv_obj_scroll_to_y(picker, (int32_t)kind * pitch, LV_ANIM_OFF);
    if (roll_error) lv_obj_set_hidden(roll_error, true);
    item->at_rest = false;
    advance_toss(item, DICE_ROLL_DURATION_MS);

    // Even identical consecutive faces have visibly different roll numbers.
    char line[48];
    snprintf(line, sizeof(line), "%s   /   Roll %u", item->roll.shape->label, ++quick_count);
    mtg_label_box_set_text(&quick_title, line);
    unsigned face = item->roll.outcome;
    if (kind == DICE_COIN) mtg_label_box_set_text(&quick_result, face == 1 ? "Heads" : "Tails");
    else {
        snprintf(line, sizeof(line), "%u", face);
        mtg_label_box_set_text(&quick_result, line);
    }
}

void dice_screen_quick(lv_obj_t *screen, lv_event_cb_t close)
{
    enum { COLUMNS = 3, ROWS = (DICE_COUNT - 1 + COLUMNS - 1) / COLUMNS };
    lv_obj_update_layout(screen);
    int width = lv_obj_get_content_width(screen), inset = mtg_action_inset(width);
    int span = width - 2 * inset;
    int coin_y = mtg_action_y(screen, ROWS + 1) - MTG_ROW_GAP;
    quick_count = 0;
    quick_title = mtg_page_title(screen, "Quick roll");
    lv_obj_null_on_delete(&quick_title.label);
    quick_result = mtg_role_box(screen, "?", inset, MTG_PAGE_TITLE_BOTTOM, span,
                                coin_y - MTG_PAGE_TITLE_BOTTOM - MTG_ROW_GAP, MTG_SECTION_NUMBER, true);
    mtg_row_action(screen, dice_catalog[DICE_COIN].label, coin_y, MTG_SLOT_FULL,
                   MTG_ACTION_PLAIN, quick_roll, DICE_COIN);
    for (int kind = 1; kind < DICE_COUNT; ++kind) {
        int col = (kind - 1) % COLUMNS, row = (kind - 1) / COLUMNS;
        int x = col * (span + MTG_ACTION_GAP) / COLUMNS;
        int right = (col + 1) * (span + MTG_ACTION_GAP) / COLUMNS - MTG_ACTION_GAP;
        mtg_action(screen, dice_catalog[kind].label, inset + x, coin_y + (row + 1) * MTG_ROW_STEP,
                   right - x, MTG_ACTION_HEIGHT, MTG_ACTION_PLAIN, quick_roll, kind);
    }
    mtg_footer_action(screen, "Back", MTG_SLOT_FULL, MTG_ACTION_PLAIN, close, 0);
}

static void picker_scrolled(lv_event_t *event)
{
    (void)event;
    int32_t offset = lv_obj_get_scroll_y(picker);
    int32_t bounded = LV_CLAMP(0, offset, (DICE_COUNT - 1) * pitch);
    if (bounded != offset) {
        lv_obj_scroll_to_y(picker, bounded, LV_ANIM_OFF);
        return;
    }
    // The divider and both moving trays must reach the panel in the same window.
    // Unloading can snap the outgoing picker immediately before the next screen draws.
    lv_display_t *display = lv_obj_get_display(picker);
    if (lv_display_get_screen_active(display) == lv_obj_get_screen(picker) &&
        !lv_display_get_screen_loading(display)) {
        board_display_present_frame(display);
    }
    unsigned nearest = nearest_item(offset);
    if (nearest == selected) return;
    park_item();
    selected = nearest;
    show_title();
}

static void picker_scroll_begin(lv_event_t *event)
{
    lv_anim_t *snap = lv_event_get_param(event);
    int32_t y = lv_obj_get_scroll_y(picker);
    if (!snap) {
        drag_start = y;
        park_item();
        return;
    }

    // LVGL predicts the landing from the release velocity. Give a deliberate
    // short swipe one step when its natural snap would return to the start.
    unsigned origin = nearest_item(drag_start);
    int32_t distance = y - drag_start;
    if (nearest_item(-snap->end_value) == origin && LV_ABS(distance) >= PICKER_SWIPE_PX) {
        int32_t target = LV_CLAMP(0, (int32_t)origin + (distance > 0 ? 1 : -1), DICE_COUNT - 1);
        lv_anim_set_values(snap, snap->start_value, -target * pitch);
    }
}

static void settle_picker(void)
{
    // Interrupt a vertical drag without letting its release throw the picker.
    for (lv_indev_t *input = lv_indev_get_next(NULL); input; input = lv_indev_get_next(input)) {
        if (lv_indev_get_scroll_obj(input) == picker) {
            lv_indev_reset(input, picker);
            if (lv_indev_get_state(input) == LV_INDEV_STATE_PRESSED) lv_indev_wait_release(input);
        }
    }
    lv_obj_scroll_to_y(picker, (int32_t)selected * pitch, LV_ANIM_OFF);
}

void dice_screen_set_covered(bool value)
{
    if (covered == value) return;
    covered = value;
    if (covered && loaded) settle_picker();
}

static void sync_sampling(void)
{
    if (loaded && motion_enabled) {
        if (!motion_timer) motion_timer = lv_timer_create(update_motion, 20, NULL);
    } else if (motion_timer) {
        lv_timer_delete(motion_timer);
        motion_timer = NULL;
    }
    board_motion_request(motion_enabled, motion_timer != NULL);
}

void dice_screen_set_motion(bool enabled)
{
    if (enabled == motion_enabled) return;
    motion_enabled = enabled;
    // A tap animation has its own clock. Settle only a sensor-driven pose.
    // Keep Retry armed if the last random draw failed.
    picker_item_t *item = &items[selected];
    if (motion.phase != DICE_MOTION_ROLL_FAILED) dice_motion_reset(&motion);
    if (loaded && !lv_anim_get(item, advance_toss)) advance_toss(item, DICE_ROLL_DURATION_MS);
    sync_sampling();
}

static void screen_lifecycle(lv_event_t *event)
{
    loaded = lv_event_get_code(event) == LV_EVENT_SCREEN_LOADED;
    sync_sampling();
    if (loaded) {
        dice_motion_reset(&motion);
        return;
    }
    if (lv_event_get_code(event) == LV_EVENT_DELETE) {
        lv_async_call_cancel(prepare_previews, picker);
        lv_anim_delete(&items[selected], advance_toss);
        return;
    }
    park_item();
    if (lv_event_get_code(event) == LV_EVENT_SCREEN_UNLOAD_START) settle_picker();
}

lv_obj_t *dice_screen_create(dice_random_fn source)
{
    covered = loaded = false;
    motion_enabled = true;
    lv_obj_t *screen = mtg_screen_create();
    page_slide_prefer_full_frame(screen);
    play_gesture_enable(screen);
    lv_obj_update_layout(screen);
    int32_t width = lv_obj_get_content_width(screen);
    pitch = lv_obj_get_content_height(screen);
    floor_side = LV_MIN(width, pitch) * MTG_TRAY_FLOOR_NUMERATOR / MTG_TRAY_FLOOR_DENOMINATOR;
    picker = lv_obj_create(screen);
    lv_obj_remove_style_all(picker);
    lv_obj_set_size(picker, width, pitch);
    lv_obj_set_scroll_dir(picker, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(picker, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_snap_y(picker, LV_SCROLL_SNAP_CENTER);
    lv_obj_set_scroll_elastic(picker, false);
    lv_obj_set_scroll_momentum(picker, true);
    play_gesture_enable(picker);

    random_word = source;
    roll_error = NULL;
    selected = DICE_COIN;
    bool trays_cover_picker = true;
    for (int i = 0; i < DICE_COUNT; ++i) {
        picker_item_t *item = &items[i];
        dice_roll_init(&item->roll, &dice_catalog[i]);
        item->roll.wall_limit = dice_tray_wall_limit(width, pitch, floor_side);
        item->preview_side = dice_render_preview_side(item->roll.shape, floor_side);
        item->pose = dice_roll_pose(&item->roll, DICE_ROLL_DURATION_MS);
        item->last_bounds = piece_bounds(item);
        item->at_rest = true;
        item->card = lv_obj_create(picker);
        lv_obj_remove_style_all(item->card);
        lv_obj_set_pos(item->card, 0, i * pitch);
        lv_obj_set_size(item->card, width, pitch);
        item->preview = NULL;
        lv_obj_set_snappable(item->card, true);
        play_gesture_on(item->card, PLAY_INPUT_TAP, toss, (intptr_t)item);
        if (!lv_obj_add_event_cb(item->card, draw_item, LV_EVENT_DRAW_MAIN, item)) trays_cover_picker = false;
    }
    int32_t wall_width = (width - floor_side) / 2;
    int32_t title_width = wall_width / 2 - MTG_TRAY_TITLE_INSET;
    int32_t title_left = width - wall_width + (wall_width - title_width) / 2;
    title = mtg_label_box(screen, title_left, 0, title_width, floor_side, MTG_TRAY_TITLE, true);
    show_title();
    // The clamped picker always has opaque, edge-to-edge trays across its viewport.
    if (trays_cover_picker) mtg_mark_opaque_rect(picker);
    lv_obj_add_event_cb(picker, picker_scrolled, LV_EVENT_SCROLL, NULL);
    lv_obj_add_event_cb(picker, picker_scroll_begin, LV_EVENT_SCROLL_BEGIN, NULL);
    lv_obj_add_event_cb(screen, screen_lifecycle, LV_EVENT_SCREEN_LOADED, NULL);
    lv_obj_add_event_cb(screen, screen_lifecycle, LV_EVENT_SCREEN_UNLOAD_START, NULL);
    lv_obj_add_event_cb(screen, screen_lifecycle, LV_EVENT_DELETE, NULL);
    lv_async_call(prepare_previews, picker);
    return screen;
}
