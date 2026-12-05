#include "page_slide.h"
#include "board_display.h"
#include "play_gesture.h"
#include "src/misc/cache/instance/lv_image_cache.h"

enum { SETTLE_MS = 150, FLICK_SPEED = 550 };

typedef struct {
    lv_obj_t *canvas;
    bool valid;
} page_image_t;

static struct {
    lv_obj_t *pages[3];
    int index, direction;
    lv_obj_t *source, *destination, *preview;
    page_image_t outgoing, incoming;
    bool (*prepare)(lv_obj_t *, lv_obj_t *);
    page_slide_effect_for_t effect_for;
    page_slide_effect_t source_effect, destination_effect;
    int32_t width, offset, previous_dx;
    bool commit, hid_bottom, painting_source, translating, rendering, watch_damage;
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
    page_image_t *image = lv_event_get_user_data(event);
    lv_draw_buf_t *buf = lv_canvas_get_draw_buf(image->canvas);
    lv_image_cache_drop(buf);
    lv_draw_buf_destroy(buf);
    *image = (page_image_t){0};
}

static bool capture(page_image_t *image, lv_obj_t *page)
{
    if (page_is_moving(page)) return false;
    int32_t width = lv_obj_get_width(page), height = lv_obj_get_height(page);
    lv_color_format_t format = lv_display_get_color_format(lv_obj_get_display(page));
    if (!image->canvas) {
        lv_draw_buf_t *buf = lv_draw_buf_create(width, height, format, LV_STRIDE_AUTO);
        if (!buf) return false;
        image->canvas = lv_canvas_create(slide.preview);
        if (!image->canvas || !lv_obj_add_event_cb(image->canvas, free_canvas, LV_EVENT_DELETE, image)) {
            if (image->canvas) lv_obj_delete(image->canvas);
            image->canvas = NULL;
            lv_draw_buf_destroy(buf);
            return false;
        }
        lv_canvas_set_draw_buf(image->canvas, buf);
        lv_obj_set_hidden(image->canvas, true);
    }
    lv_draw_buf_t *buf = lv_canvas_get_draw_buf(image->canvas);
    if ((int32_t)buf->header.w != width || (int32_t)buf->header.h != height || buf->header.cf != format)
        return false;
    lv_image_cache_drop(buf);
    lv_layer_t layer;
    lv_canvas_init_layer(image->canvas, &layer);
    lv_obj_redraw(&layer, page);
    lv_canvas_finish_layer(image->canvas, &layer);
    return true;
}

static void begin_preview(void)
{
    lv_display_t *display = lv_obj_get_display(slide.preview);
    lv_obj_t *bottom = lv_display_get_layer_bottom(display);
    int32_t width = lv_display_get_horizontal_resolution(display);
    int32_t height = lv_display_get_vertical_resolution(display);
    lv_obj_update_layout(slide.source);
    lv_obj_update_layout(slide.destination);
    bool source_opaque = opaque_page(slide.source, width, height);
    bool opaque = opaque_page(slide.destination, width, height);
    // LVGL fills the backdrop when neither individual page covers the display.
    // Leave an application-owned or previously hidden bottom layer alone.
    slide.hid_bottom = opaque && source_opaque &&
                       !lv_obj_is_hidden(bottom) && lv_obj_get_child_count(bottom) == 0;
    if (slide.hid_bottom) lv_obj_set_hidden(bottom, true);
    slide.source_effect = slide.effect_for ? slide.effect_for(slide.source, slide.destination) : NULL;
    slide.destination_effect = slide.effect_for ? slide.effect_for(slide.destination, slide.source) : NULL;
    slide.incoming.valid = !slide.destination_effect && opaque && capture(&slide.incoming, slide.destination);

    // Suppress only LVGL's automatic paint of the active root. It remains
    // visible to hit testing and invalidation. The preview can still draw it
    // directly with lv_obj_redraw if its contents change during the gesture.
    lv_style_value_t local;
    if (!slide.source_effect && slide.watch_damage && source_opaque &&
        lv_obj_get_style_opa_layered(slide.source, 0) == LV_OPA_COVER &&
        lv_obj_get_local_style_prop(slide.source, LV_STYLE_OPA_LAYERED, &local, 0) == LV_STYLE_RES_NOT_FOUND &&
        capture(&slide.outgoing, slide.source)) {
        lv_obj_set_style_opa_layered(slide.source, LV_OPA_TRANSP, 0);
        slide.painting_source = true;
        slide.outgoing.valid = true;
    }
}

void page_slide_invalidate_page(lv_obj_t *page)
{
    if (!slide.destination) return;
    if (page == slide.source) slide.outgoing.valid = false;
    if (page == slide.destination) {
        slide.incoming.valid = false;
        lv_area_t area;
        lv_obj_get_coords(page, &area);
        lv_obj_invalidate_area(slide.preview, &area);
    }
}

void page_slide_invalidate_snapshot(void)
{
    slide.outgoing.valid = slide.incoming.valid = false;
    if (slide.preview && slide.destination) lv_obj_invalidate(slide.preview);
}

static void draw_page(lv_layer_t *layer, lv_obj_t *page, page_image_t *snapshot)
{
    if (snapshot->valid && lv_anim_count_running() && page_is_moving(page)) snapshot->valid = false;
    if (!snapshot->valid) {
        lv_obj_redraw(layer, page);
        return;
    }
    lv_area_t area;
    lv_obj_get_coords(page, &area);
    lv_draw_image_dsc_t image;
    lv_draw_image_dsc_init(&image);
    image.src = lv_canvas_get_draw_buf(snapshot->canvas);
    lv_draw_image(layer, &image, &area);
}

static void draw_preview(lv_event_t *event)
{
    if (!slide.destination) return;
    lv_layer_t *layer = lv_event_get_layer(event);
    if (slide.painting_source) draw_page(layer, slide.source, &slide.outgoing);
    draw_page(layer, slide.destination, &slide.incoming);
}

// LVGL does not invalidate an inactive screen when a marquee or list moves.
// While the finger holds a neighbor in view, schedule its exposed portion for
// the next refresh. The last scheduled frame also paints the settled position.
static void refresh_neighbor(void)
{
    if (!slide.destination || !lv_anim_count_running() || !page_is_moving(slide.destination)) return;
    page_slide_invalidate_page(slide.destination);
}

// LVGL also sends INVALIDATE_AREA while probing strip alignment during a
// render. Only actual damage outside our translation changes the source.
// Full mode skips INVALIDATE_AREA and sends REFR_REQUEST directly.
static void watch_preview(lv_event_t *event)
{
    switch (lv_event_get_code(event)) {
    case LV_EVENT_RENDER_START: slide.rendering = true; break;
    case LV_EVENT_RENDER_READY: slide.rendering = false; break;
    case LV_EVENT_REFR_READY: refresh_neighbor(); break;
    case LV_EVENT_INVALIDATE_AREA:
        if (!slide.translating && !slide.rendering) slide.outgoing.valid = false;
        break;
    case LV_EVENT_REFR_REQUEST:
        if (slide.outgoing.valid && !slide.translating &&
            lv_display_get_render_mode(lv_event_get_target(event)) == LV_DISPLAY_RENDER_MODE_FULL)
            slide.outgoing.valid = false;
        break;
    default: break;
    }
}

// Reserve the first application flag on page roots for dense artwork. It
// follows the page lifetime and works in either direction across a boundary.
enum { FULL_FRAME_PAGE = 0 };

void page_slide_prefer_full_frame(lv_obj_t *page)
{
    lv_obj_set_user_flag(page, FULL_FRAME_PAGE, true);
}

static void present_slide(void)
{
    // A single bounding box spans nearly the whole screen even on sparse
    // slides. Let the ordinary strip renderer crop each band independently.
    // A moving textured tray benefits from one continuous full-frame write.
    if (lv_obj_get_user_flag(slide.source, FULL_FRAME_PAGE) ||
        lv_obj_get_user_flag(slide.destination, FULL_FRAME_PAGE))
        board_display_present_frame(lv_obj_get_display(slide.preview));
    lv_obj_invalidate(slide.preview);
}

static void set_offset(void *target, int32_t offset)
{
    (void)target;
    if (offset == slide.offset) return;
    int32_t source_x = slide.direction * offset;
    int32_t other_x = source_x - slide.direction * slide.width;
    slide.translating = true;
    if (slide.source_effect) slide.source_effect(offset, slide.width);
    if (slide.destination_effect) slide.destination_effect(slide.width - offset, slide.width);
    lv_obj_set_x(slide.source, source_x);
    lv_obj_set_x(slide.destination, other_x);
    // Flush layout damage from the translation before watching for edits again.
    lv_obj_update_layout(slide.source);
    lv_obj_update_layout(slide.destination);
    slide.offset = offset;
    present_slide();
    slide.translating = false;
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
    if (slide.source_effect) slide.source_effect(0, slide.width);
    if (slide.destination_effect) slide.destination_effect(0, slide.width);
    lv_obj_set_x(slide.source, 0);
    lv_obj_set_x(slide.destination, 0);
    lv_obj_update_layout(slide.source);
    lv_obj_update_layout(slide.destination);
    present_slide();
    if (slide.hid_bottom) {
        lv_obj_set_hidden(lv_display_get_layer_bottom(lv_obj_get_display(slide.preview)), false);
        slide.hid_bottom = false;
    }
    if (slide.painting_source) {
        lv_obj_remove_local_style_prop(slide.source, LV_STYLE_OPA_LAYERED, 0);
        slide.painting_source = false;
        // Return the optional second page to the heap between swipes.
        lv_obj_delete(slide.outgoing.canvas);
    }
    slide.incoming.valid = false;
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
        lv_obj_set_hidden(slide.preview, false);
        begin_preview();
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
                     bool (*prepare)(lv_obj_t *, lv_obj_t *), page_slide_effect_for_t effect_for)
{
    slide.pages[0] = left;
    slide.pages[1] = center;
    slide.pages[2] = right;
    slide.source = NULL;
    slide.destination = NULL;
    slide.offset = 0;
    slide.hid_bottom = false;
    slide.painting_source = false;
    slide.prepare = prepare;
    slide.effect_for = effect_for;
    slide.preview = lv_obj_create(lv_layer_top());
    lv_obj_null_on_delete(&slide.preview);
    lv_obj_remove_style_all(slide.preview);
    lv_obj_set_size(slide.preview, lv_pct(100), lv_pct(100));
    lv_obj_set_scrollable(slide.preview, false);
    lv_obj_set_hidden(slide.preview, true);
    lv_obj_add_event_cb(slide.preview, draw_preview, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(slide.preview, swallow_press, LV_EVENT_PRESSED, NULL);
    lv_display_t *display = lv_obj_get_display(slide.preview);
    slide.watch_damage = lv_display_add_event_cb(display, watch_preview, LV_EVENT_ALL, NULL) != NULL;
    play_gesture_set_navigation(navigate);
}
