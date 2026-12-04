#include "page_slide.h"
#include "board_display.h"
#include "play_gesture.h"
#include "src/misc/cache/instance/lv_image_cache.h"

enum { SETTLE_MS = 150, FLICK_SPEED = 550 };

static struct {
    lv_obj_t *pages[3];
    int index, direction;
    lv_obj_t *source, *destination, *preview, *canvas;
    bool (*prepare)(lv_obj_t *, lv_obj_t *);
    int32_t width, offset, previous_dx;
    bool commit, cached, hid_bottom;
} slide;

static bool opaque_page(lv_obj_t *page, int32_t width, int32_t height)
{
    return !lv_obj_is_hidden(page) && lv_obj_get_x(page) == 0 && lv_obj_get_y(page) == 0 &&
           lv_obj_get_width(page) == width && lv_obj_get_height(page) == height &&
           lv_obj_get_style_bg_opa(page, 0) == LV_OPA_COVER &&
           lv_obj_get_style_opa(page, 0) == LV_OPA_COVER && lv_obj_get_style_radius(page, 0) == 0;
}

static bool page_is_moving(lv_obj_t *obj)
{
    // Includes LVGL momentum/snap animations on nested lists and pressed-scroll ownership.
    if (lv_anim_get(obj, NULL) || lv_obj_is_scrolling(obj)) return true;
    uint32_t count = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < count; ++i)
        if (page_is_moving(lv_obj_get_child(obj, i))) return true;
    return false;
}

static void free_canvas(lv_event_t *event)
{
    lv_draw_buf_t *buf = lv_event_get_user_data(event);
    lv_image_cache_drop(buf);
    lv_draw_buf_destroy(buf);
    slide.canvas = NULL;
    slide.cached = false;
}

static void begin_preview(void)
{
    lv_display_t *display = lv_obj_get_display(slide.preview);
    lv_obj_t *bottom = lv_display_get_layer_bottom(display);
    int32_t width = lv_display_get_horizontal_resolution(display);
    int32_t height = lv_display_get_vertical_resolution(display);
    lv_obj_update_layout(slide.destination);
    bool opaque = opaque_page(slide.destination, width, height);
    // LVGL fills the backdrop when neither individual page covers the display.
    // Leave an application-owned or previously hidden bottom layer alone.
    slide.hid_bottom = opaque && opaque_page(slide.source, width, height) &&
                       !lv_obj_is_hidden(bottom) && lv_obj_get_child_count(bottom) == 0;
    if (slide.hid_bottom) lv_obj_set_hidden(bottom, true);
    if (!opaque || page_is_moving(slide.destination)) return;

    lv_color_format_t format = lv_display_get_color_format(display);
    if (!slide.canvas) {
        lv_draw_buf_t *buf = lv_draw_buf_create(width, height, format, LV_STRIDE_AUTO);
        if (!buf) return;
        slide.canvas = lv_canvas_create(slide.preview);
        if (!slide.canvas || !lv_obj_add_event_cb(slide.canvas, free_canvas, LV_EVENT_DELETE, buf)) {
            if (slide.canvas) lv_obj_delete(slide.canvas);
            slide.canvas = NULL;
            lv_draw_buf_destroy(buf);
            return;
        }
        lv_canvas_set_draw_buf(slide.canvas, buf);
        lv_obj_set_hidden(slide.canvas, true);
    }
    lv_draw_buf_t *buf = lv_canvas_get_draw_buf(slide.canvas);
    if ((int32_t)buf->header.w != width || (int32_t)buf->header.h != height || buf->header.cf != format) return;
    // Capture the stationary, inactive page again on every gesture, after any
    // changes to values, theme or landed dice. The active page remains live.
    lv_image_cache_drop(buf);
    lv_layer_t layer;
    lv_canvas_init_layer(slide.canvas, &layer);
    lv_obj_redraw(&layer, slide.destination);
    lv_canvas_finish_layer(slide.canvas, &layer);
    slide.cached = true;
}

void page_slide_invalidate_snapshot(void)
{
    slide.cached = false;
    if (slide.preview && slide.destination) lv_obj_invalidate(slide.preview);
}

static void draw_preview(lv_event_t *event)
{
    if (!slide.destination) return;
    lv_layer_t *layer = lv_event_get_layer(event);
    // An inactive list can start a delayed scroll after the first movement.
    if (slide.cached && lv_anim_count_running() && page_is_moving(slide.destination)) slide.cached = false;
    if (!slide.cached) {
        lv_obj_redraw(layer, slide.destination);
        return;
    }
    lv_area_t area;
    lv_obj_get_coords(slide.destination, &area);
    lv_draw_image_dsc_t image;
    lv_draw_image_dsc_init(&image);
    image.src = lv_canvas_get_draw_buf(slide.canvas);
    lv_draw_image(layer, &image, &area);
}

// LVGL does not invalidate an inactive screen when a marquee or list moves.
// While the finger holds a neighbor in view, schedule its exposed portion for
// the next refresh. The last scheduled frame also paints the settled position.
static void refresh_neighbor(lv_event_t *event)
{
    (void)event;
    if (!slide.destination || !lv_anim_count_running() || !page_is_moving(slide.destination)) return;
    slide.cached = false;
    lv_area_t area;
    lv_obj_get_coords(slide.destination, &area);
    lv_obj_invalidate_area(slide.preview, &area);
}

static void set_offset(void *target, int32_t offset)
{
    (void)target;
    if (offset == slide.offset) return;
    int32_t source_x = slide.direction * offset;
    int32_t other_x = source_x - slide.direction * slide.width;
    lv_obj_set_x(slide.source, source_x);
    lv_obj_set_x(slide.destination, other_x);
    // LVGL lays out the active screen itself. The sibling is still an inactive root.
    lv_obj_update_layout(slide.destination);
    slide.offset = offset;
    board_display_present_frame(lv_obj_get_display(slide.preview));
    lv_obj_invalidate(slide.preview);
}

lv_obj_t *page_slide_target(void)
{
    return slide.source && slide.commit ? slide.destination : lv_screen_active();
}

// A drag can cross the middle page in either direction. Put the previous
// neighbor and backdrop away before capturing the other side.
static void end_preview(void)
{
    if (!slide.destination) return;
    lv_obj_set_x(slide.source, 0);
    lv_obj_set_x(slide.destination, 0);
    lv_obj_update_layout(slide.source);
    lv_obj_update_layout(slide.destination);
    board_display_present_frame(lv_obj_get_display(slide.preview));
    if (slide.hid_bottom) {
        lv_obj_set_hidden(lv_display_get_layer_bottom(lv_obj_get_display(slide.preview)), false);
        slide.hid_bottom = false;
    }
    slide.cached = false;
    lv_obj_set_hidden(slide.preview, true);
    slide.destination = NULL;
    slide.offset = 0;
}

void page_slide_finish(void)
{
    if (!slide.source) return;
    lv_anim_delete(&slide, set_offset);
    lv_obj_t *next = page_slide_target();
    end_preview();
    slide.source = NULL;
    if (next != lv_screen_active()) lv_screen_load(next);
}

void page_slide_interrupt(void)
{
    play_gesture_cancel();
    page_slide_finish();
    for (lv_indev_t *p = lv_indev_get_next(NULL); p; p = lv_indev_get_next(p))
        if (lv_indev_get_state(p) == LV_INDEV_STATE_PRESSED) lv_indev_wait_release(p);
}

static void settled(lv_anim_t *animation)
{
    (void)animation;
    page_slide_finish();
}

static void navigate(lv_obj_t *screen, play_navigation_phase_t phase, int32_t dx, int32_t velocity)
{
    if (screen != lv_screen_active()) return;
    if (phase == PLAY_NAV_CANCEL) {
        page_slide_finish();
        return;
    }
    if (!slide.source) {
        if (phase != PLAY_NAV_DRAG) return;
        int index = 0;
        while (index < 3 && slide.pages[index] != screen) ++index;
        if (index == 3) return;
        slide.index = index;
        slide.source = screen;
        slide.width = lv_obj_get_width(screen);
        slide.previous_dx = 0;
        slide.commit = false;
        lv_obj_set_clickable(slide.preview, false);
    }
    // Positive displacement reveals the page on the left. Consume motion
    // at either outer stop so a reversal takes effect on the next pixel.
    int32_t delta = dx - slide.previous_dx;
    slide.previous_dx = dx;
    int32_t x = LV_CLAMP(slide.index < 2 ? -slide.width : 0,
                         slide.direction * slide.offset + delta,
                         slide.index > 0 ? slide.width : 0);
    int direction = (x > 0) - (x < 0);
    if (slide.destination && direction != slide.direction) end_preview();
    if (direction && !slide.destination) {
        lv_obj_t *next = slide.pages[slide.index - direction];
        if (slide.prepare && !slide.prepare(screen, next)) {
            slide.source = NULL;
            return;
        }
        slide.direction = direction;
        slide.destination = next;
        begin_preview();
        lv_obj_set_hidden(slide.preview, false);
    }
    int32_t offset = direction * x;
    if (slide.destination) set_offset(&slide, offset);
    if (phase != PLAY_NAV_RELEASE) return;
    if (!slide.destination) {
        page_slide_finish();
        return;
    }

    int32_t speed = velocity * direction;
    // A recent flick can finish a short swipe or reverse a longer pull.
    slide.commit = offset >= slide.width / 3;
    if (offset >= slide.width / 10 && LV_ABS(speed) >= FLICK_SPEED) slide.commit = speed > 0;
    int32_t end = slide.commit ? slide.width : 0;
    if (end == slide.offset) {
        page_slide_finish();
        return;
    }
    lv_obj_set_clickable(slide.preview, true);
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, &slide);
    lv_anim_set_values(&animation, slide.offset, end);
    lv_anim_set_duration(&animation, SETTLE_MS);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(&animation, set_offset);
    lv_anim_set_completed_cb(&animation, settled);
    if (!lv_anim_start(&animation)) page_slide_finish();
}

static void swallow_press(lv_event_t *event)
{
    // A second finger-down during the short settle belongs to neither page.
    lv_indev_t *pointer = lv_event_get_indev(event);
    if (pointer) lv_indev_wait_release(pointer);
}

void page_slide_init(lv_obj_t *left, lv_obj_t *center, lv_obj_t *right,
                     bool (*prepare)(lv_obj_t *, lv_obj_t *))
{
    slide.pages[0] = left;
    slide.pages[1] = center;
    slide.pages[2] = right;
    slide.source = NULL;
    slide.destination = NULL;
    slide.offset = 0;
    slide.hid_bottom = false;
    slide.cached = false;
    slide.prepare = prepare;
    slide.preview = lv_obj_create(lv_layer_top());
    lv_obj_null_on_delete(&slide.preview);
    lv_obj_remove_style_all(slide.preview);
    lv_obj_set_size(slide.preview, lv_pct(100), lv_pct(100));
    lv_obj_set_scrollable(slide.preview, false);
    lv_obj_set_hidden(slide.preview, true);
    lv_obj_add_event_cb(slide.preview, draw_preview, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(slide.preview, swallow_press, LV_EVENT_PRESSED, NULL);
    lv_display_add_event_cb(lv_obj_get_display(slide.preview), refresh_neighbor, LV_EVENT_REFR_READY, NULL);
    play_gesture_set_navigation(navigate);
}
