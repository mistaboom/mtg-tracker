#include "board_display.h"
#include "bsp/display.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_co5300.h"
#include "esp_lv_adapter.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = BSP_LCD_H_RES, H = BSP_LCD_V_RES, STRIP = W * 128 };
static uint16_t physical[W * H], expected[W * H], input[STRIP], inflight_copy[W * H];
static const uint16_t *pending, *submitted_pixels;
static lv_area_t window;
static esp_lv_adapter_draw_bitmap_callbacks_t registered;
static void *callback_ctx;
static bool fail_next, partial_failure, fail_drain, starve_middle;
static unsigned drains;
static void complete_transfer(void);
static esp_err_t submit(lv_display_t *display, int x, int y, int w, int h);
static unsigned invalidations, lv_flushes, panel_writes, omit_flush;
static bool check_inflight, no_page;
static unsigned full_allocations;
typedef enum { SETUP_OK, FAIL_SHADOW, FAIL_PACKING, FAIL_REGISTER } setup_fault_t;
static setup_fault_t setup_fault;
static unsigned allocations, allocations_live, registrations, injected, default_writes;

void *heap_caps_malloc(size_t size, uint32_t caps)
{
    // The three SPI staging allocations share internal DMA RAM with Wi-Fi.
    // The display optimizer must keep its long-lived pixel storage in PSRAM.
    assert(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    ++allocations;
    if ((setup_fault == FAIL_SHADOW && size == sizeof(physical)) ||
        (setup_fault == FAIL_PACKING && size == sizeof(input))) {
        ++injected;
        return NULL;
    }
    if (size == W * H * sizeof(uint16_t) && ++full_allocations == 2 && no_page) return NULL;
    void *ptr = malloc(size);
    if (ptr) {
        ++allocations_live;
        memset(ptr, 0x55, size);
    }
    return ptr;
}
void heap_caps_free(void *ptr)
{
    if (ptr) { assert(allocations_live); --allocations_live; }
    free(ptr);
}

esp_err_t esp_lv_adapter_set_draw_bitmap_callbacks(lv_display_t *display,
                                                   const esp_lv_adapter_draw_bitmap_callbacks_t *callbacks,
                                                   void *ctx)
{
    assert(display);
    ++registrations;
    if (setup_fault == FAIL_REGISTER) { ++injected; return ESP_FAIL; }
    registered = callbacks ? *callbacks : (esp_lv_adapter_draw_bitmap_callbacks_t){0};
    callback_ctx = ctx;
    return ESP_OK;
}
esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t panel, int x1, int y1,
                                    int x2, int y2, const void *pixels)
{
    (void)panel;
    if (partial_failure && pending) {
        // The CO5300 driver starts a new window with a polling address command,
        // which must drain any chunks a previous failed submission left queued.
        complete_transfer();
        partial_failure = false;
    }
    assert(!pending && !((x1 | y1 | x2 | y2) & 1));
    assert(x1 >= 0 && x2 <= W && x2 > x1 && y1 >= 0 && y2 <= H && y2 > y1);
    // Model a group-enabled display where some strips fit but the middle
    // keeps failing, including during the first scheduled repaint.
    if (starve_middle && y1 <= H / 2 && y2 > H / 2) return ESP_FAIL;
    if (fail_next) {
        if (partial_failure) {
            // Conservatively hold the source itself until the first chunk drains.
            // Its exact contents must survive if the next chunk cannot queue.
            int lines = LV_MIN(y2 - y1, 8);
            pending = pixels;
            window = (lv_area_t){x1, y1, x2 - 1, y1 + lines - 1};
            memcpy(inflight_copy, pending, lv_area_get_size(&window) * sizeof(*pending));
        }
        fail_next = false;
        return ESP_FAIL;
    }
    ++panel_writes;
    pending = pixels;
    submitted_pixels = pixels;
    if (check_inflight) memcpy(inflight_copy, pending, (x2 - x1) * (y2 - y1) * sizeof(*pending));
    window = (lv_area_t){x1, y1, x2 - 1, y2 - 1};
    return ESP_OK;
}

static void complete_transfer(void)
{
    if (!pending) return;
    int width = lv_area_get_width(&window);
    if (check_inflight) assert(!memcmp(inflight_copy, pending, lv_area_get_size(&window) * sizeof(*pending)));
    for (int y = window.y1; y <= window.y2; ++y)
        memcpy(physical + y * W + window.x1, pending + (y - window.y1) * width,
               width * sizeof(*pending));
    pending = NULL;
}

esp_err_t esp_lcd_panel_io_tx_param(esp_lcd_panel_io_handle_t io, int command,
                                    const void *params, size_t size)
{
    (void)io;
    assert(command == -1 && !params && size == 0);
    ++drains;
    if (fail_drain) {
        fail_drain = false;
        return ESP_FAIL;
    }
    complete_transfer();
    partial_failure = false;
    return ESP_OK;
}

static void test_partial_dma_failure(lv_display_t *display)
{
    // Both crops use the same packing strip. A failed barrier must prevent
    // the second crop from overwriting it until the outstanding prefix drains.
    check_inflight = true;
    for (unsigned barrier_fault = 0; barrier_fault < 2; ++barrier_fault) {
        for (unsigned patch = 0; patch < 2; ++patch) {
            int y = 200 + 60 * patch;
            for (int row = 0; row < 40; ++row) {
                memcpy(input + row * W, physical + (row + y) * W, W * sizeof(*input));
                memset(input + row * W + 8, 0x22 + 0x30 * barrier_fault + patch, 400 * sizeof(*input));
            }
            unsigned before = drains;
            fail_next = patch == 0;
            if (fail_next) partial_failure = true;
            fail_drain = barrier_fault;
            if (patch && barrier_fault) {
                assert(registered.custom_draw_bitmap(display, NULL, 0, y, W, y + 40, input, callback_ctx) == ESP_FAIL);
                assert(pending && drains == before + 1);
                before = drains;
            }
            esp_err_t err = registered.custom_draw_bitmap(display, NULL, 0, y, W, y + 40, input, callback_ctx);
            if (patch == 0) {
                assert(err == ESP_FAIL && drains == before + 1);
                assert((pending != NULL) == (barrier_fault != 0));
            } else {
                assert(err == ESP_OK && drains == before + barrier_fault);
                complete_transfer();
            }
        }
        // The failed first window latched only a prefix. Repair every pixel
        // (including the uncertain rows), then check it against an unfiltered redraw.
        memcpy(expected, physical, sizeof(physical));
        memset(input, 0x55, W * 40 * sizeof(*input));
        submit(display, 0, 200, W, 40);
    }
}

// Expect exactly the framebuffer an unfiltered panel write would produce.
static esp_err_t submit(lv_display_t *display, int x, int y, int w, int h)
{
    assert(w * h <= STRIP);
    esp_err_t err = registered.custom_draw_bitmap(display, NULL, x, y, x + w, y + h, input, callback_ctx);
    if (err == ESP_FAIL) return err;
    assert((err == ESP_OK) == (pending != NULL));
    for (int row = 0; row < h; ++row)
        memcpy(expected + (y + row) * W + x, input + row * w, w * sizeof(*input));
    complete_transfer();
    assert(memcmp(physical, expected, sizeof(physical)) == 0);
    return err;
}

static void invalidated(lv_event_t *event) { (void)event; ++invalidations; }

static void flush_panel(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    ++lv_flushes;
    if (omit_flush == lv_flushes) {
        lv_display_flush_ready(display);
        return;
    }
    esp_err_t err;
    if (registered.custom_draw_bitmap) {
        err = registered.custom_draw_bitmap(display, NULL, area->x1, area->y1,
                                            area->x2 + 1, area->y2 + 1, pixels, callback_ctx);
    } else {
        ++default_writes;
        err = esp_lcd_panel_draw_bitmap(NULL, area->x1, area->y1, area->x2 + 1, area->y2 + 1, pixels);
    }
    if (err == ESP_ERR_NOT_ALLOWED || err == ESP_FAIL) lv_display_flush_ready(display);
    else assert(err == ESP_OK);
}

static void wait_panel(lv_display_t *display)
{
    (void)display;
    complete_transfer();
}

// This scene has two opaque, square, borderless objects, so its independently
// computed reference covers every pixel without consulting the panel shadow.
static void check_scene(const uint16_t *image, lv_obj_t *screen, lv_obj_t *piece)
{
    lv_area_t bounds;
    lv_obj_get_coords(piece, &bounds);
    uint16_t bg = lv_color_to_u16(lv_obj_get_style_bg_color(screen, 0));
    uint16_t fg = lv_color_to_u16(lv_obj_get_style_bg_color(piece, 0));
    if (lv_display_get_color_format(lv_obj_get_display(screen)) == LV_COLOR_FORMAT_RGB565_SWAPPED) {
        bg = (uint16_t)(bg << 8 | bg >> 8);
        fg = (uint16_t)(fg << 8 | fg >> 8);
    }
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            bool inside = x >= bounds.x1 && x <= bounds.x2 && y >= bounds.y1 && y <= bounds.y2;
            assert(image[y * W + x] == (inside ? fg : bg));
        }
}

static unsigned timer_count(void)
{
    unsigned count = 0;
    for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) ++count;
    return count;
}

static void test_setup_fallback(lv_display_t *display)
{
    // board_display_optimize selects the panel's wire order on ESP, before
    // attempting any allocation. The adapter passes these bytes straight through.
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565_SWAPPED);
    lv_display_set_flush_cb(display, flush_panel);
    lv_display_set_flush_wait_cb(display, wait_panel);
    lv_obj_t *screen = lv_display_get_screen_active(display);
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_t *piece = lv_obj_create(screen);
    lv_obj_remove_style_all(piece);
    lv_obj_set_size(piece, 200, 100);
    lv_obj_set_style_bg_opa(piece, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(piece, lv_color_hex(0x14cc74), 0);
    unsigned timers = timer_count(), events = lv_display_get_event_count(display);
    for (setup_fault_t fault = FAIL_SHADOW; fault <= FAIL_REGISTER; ++fault) {
        unsigned attempts = registrations, faults = injected;
        setup_fault = fault;
        board_display_optimize(display);
        setup_fault = SETUP_OK; // Any unintended later setup retry would now succeed.
        assert(injected == faults + 1 && !allocations_live);
        assert(registrations == attempts + (fault == FAIL_REGISTER));
        assert(!registered.custom_draw_bitmap && timer_count() == timers);
        assert(lv_display_get_event_count(display) == events);
        unsigned allocated = allocations, tried = registrations;
        lv_obj_set_pos(piece, 38 * fault, 66 * fault);
        lv_obj_set_style_bg_color(screen, lv_color_hex(0x162948 * fault), 0);
        // Force two copies of the same scene. The adapter's original flush must
        // transmit all four strips both times, even when the pixels match.
        for (unsigned redraw = 0; redraw < 2; ++redraw) {
            lv_obj_invalidate(screen);
            unsigned writes = default_writes;
            lv_display_refr_timer(lv_display_get_refr_timer(display));
            complete_transfer();
            assert(default_writes == writes + (H + 127) / 128 && panel_writes == default_writes);
            check_scene(physical, screen, piece);
        }
        unsigned before = invalidations, writes = panel_writes;
        board_display_present_frame(display);
        for (unsigned i = 0; i < 3; ++i) {
            lv_tick_inc(110); // Advance beyond the optimization retry timer's period.
            lv_timer_handler();
            lv_display_refr_timer(lv_display_get_refr_timer(display));
        }
        assert(invalidations == before && panel_writes == writes);
        assert(allocations == allocated && registrations == tried && !allocations_live);
        assert(!registered.custom_draw_bitmap && timer_count() == timers);
    }
}

static void test_page_presentation(lv_display_t *display, lv_obj_t *screen, lv_obj_t *piece)
{
    for (int frame = 0; frame < 20; ++frame) {
        lv_obj_set_x(piece, (frame * 46) % W - 80);
        lv_obj_set_style_bg_color(screen, lv_color_hex(0xffcc00 - frame * 131073), 0);
        unsigned writes = panel_writes;
        lv_flushes = 0;
        board_display_present_frame(display);
        lv_display_refr_timer(lv_display_get_refr_timer(display));
        assert(lv_flushes == (no_page ? 4 : 1) && panel_writes == writes + 1 && pending);
        assert(window.x1 == 0 && window.x2 == W - 1 && window.y1 == 0 && window.y2 == H - 1);
        check_scene(pending, screen, piece);
        // Leave complete frames in flight across both another page presentation
        // and an ordinary, narrow object update. wait_panel checks immutability.
        if (frame % 3 == 0) {
            lv_obj_set_style_bg_color(piece, lv_color_hex(frame * 712563 + 12), 0);
            lv_display_refr_timer(lv_display_get_refr_timer(display));
        }
    }
    complete_transfer();
    check_scene(physical, screen, piece);

    for (int fault = 0; fault < (no_page ? 3 : 2); ++fault) {
        lv_obj_set_style_bg_color(screen, lv_color_hex(0x334499 + fault * 0x5218), 0);
        fail_next = fault == 0;
        omit_flush = fault == 0 ? 0 : (fault == 1 ? (no_page ? 4 : 1) : 2);
        lv_flushes = 0;
        board_display_present_frame(display);
        lv_display_refr_timer(lv_display_get_refr_timer(display));
        assert(!fail_next);
        omit_flush = 0;
        unsigned before = invalidations;
        lv_tick_inc(110);
        lv_timer_handler();
        assert(invalidations > before);
        lv_display_refr_timer(lv_display_get_refr_timer(display));
        complete_transfer();
        check_scene(physical, screen, piece);
    }
}

// Mirror the adapter's CO5300 area rounder, including LVGL's strip-height probes.
static void round_window(lv_event_t *event)
{
    lv_area_t *area = lv_event_get_invalidated_area(event);
    area->x1 &= ~1;
    area->y1 &= ~1;
    area->x2 |= 1;
    area->y2 |= 1;
}

static void refresh(lv_display_t *display)
{
    lv_display_refr_timer(lv_display_get_refr_timer(display));
}

static void test_adaptive_motion(lv_display_t *display, lv_obj_t *screen, lv_obj_t *piece)
{
    lv_display_add_event_cb(display, round_window, LV_EVENT_INVALIDATE_AREA, NULL);
    const lv_area_t viewport = {40, 96, 447, 383}; // Settings, including the scrollbar
    lv_obj_set_pos(piece, 40, 96);
    lv_obj_set_size(piece, 408, 288);
    refresh(display);
    complete_transfer();
    check_scene(physical, screen, piece);

    for (int i = 0; i < 6; ++i) {
        unsigned writes = panel_writes;
        lv_obj_set_style_bg_color(piece, lv_color_hex(0x136688 + i * 0x171310), 0);
        board_display_present_region(display, &viewport);
        // A second, smaller hint must not displace the list.
        board_display_present_region(display, &(lv_area_t){18, 0, 31, 15});
        refresh(display);
        assert(pending && panel_writes == writes + (no_page ? 2 : 1));
        if (!no_page)
            assert(window.x1 == 40 && window.y1 == 96 && window.x2 == 447 && window.y2 == 383);

        if (i % 2 == 0) {
            // Switch directly from a list DMA to a full swipe. A stale request
            // from a nested list cannot override the whole-page presentation.
            board_display_present_frame(display);
            board_display_present_region(display, &viewport);
            lv_obj_set_style_bg_color(screen, lv_color_hex(0x851020 + i * 0x101010), 0);
            writes = panel_writes;
            refresh(display);
            assert(panel_writes == writes + 1 && pending && lv_area_get_size(&window) == W * H);
        }
        complete_transfer();
        check_scene(physical, screen, piece);
    }

    // At rest the previous request has expired and the shadow includes the
    // complete list. Even a forced repaint of the same content costs no write.
    unsigned writes = panel_writes;
    lv_obj_invalidate(piece);
    lv_flushes = 0;
    refresh(display);
    assert(lv_flushes > 2 && panel_writes == writes);

    // Unrelated live changes before and after the list must also reach the
    // display, even when the region finishes before LVGL's last flush.
    lv_obj_t *status = lv_obj_create(screen);
    lv_obj_remove_style_all(status);
    lv_obj_set_pos(status, 100, 20);
    lv_obj_set_size(status, 60, 24);
    lv_obj_set_style_bg_opa(status, LV_OPA_COVER, 0);
    refresh(display);
    complete_transfer();
    for (int first = 0; first < 2; ++first) {
        lv_color_t color = lv_color_hex(first ? 0xff3010 : 0x338844);
        writes = panel_writes;
        if (first) lv_obj_set_style_bg_color(status, color, 0);
        lv_obj_set_style_bg_color(piece, color, 0);
        board_display_present_region(display, &viewport);
        if (!first) lv_obj_set_style_bg_color(status, color, 0);
        refresh(display);
        complete_transfer();
        assert(panel_writes == writes + (no_page ? 3 : 2));
        assert(physical[30 * W + 120] == lv_color_to_u16(color));
        assert(physical[360 * W + 120] == lv_color_to_u16(color));
    }
    lv_obj_delete(status);

    // A moving widget can be partly offscreen. Clip and round its visible area.
    lv_obj_set_pos(piece, -21, 95);
    refresh(display);
    complete_transfer();
    lv_obj_set_style_bg_color(piece, lv_color_hex(0x338822), 0);
    lv_area_t bounds;
    lv_obj_get_coords(piece, &bounds);
    board_display_present_region(display, &bounds);
    refresh(display);
    if (!no_page)
        assert(pending && window.x1 == 0 && window.y1 == 94 && window.x2 == 387 && window.y2 == 383);
    complete_transfer();
    check_scene(physical, screen, piece);

    // Force an interrupted gather, then a failed send. Neither can leave
    // the list stuck until the next gesture.
    if (!no_page) {
        for (int fault = 0; fault < 3; ++fault) {
            lv_obj_set_style_bg_color(piece, lv_color_hex(0x1155aa + fault * 0x552200), 0);
            board_display_present_region(display, &bounds);
            lv_flushes = 0;
            omit_flush = fault;
            fail_next = fault == 0;
            refresh(display);
            assert(!fail_next);
            omit_flush = 0;
            lv_tick_inc(110);
            lv_timer_handler();
            refresh(display);
            complete_transfer();
            check_scene(physical, screen, piece);
        }

        // A partially queued list can still own the spare page after the
        // adapter reports failure. Start a swipe before the retry timer runs.
        lv_obj_set_style_bg_color(piece, lv_color_hex(0x8381cd), 0);
        board_display_present_region(display, &bounds);
        fail_next = partial_failure = fail_drain = true;
        refresh(display);
        assert(pending && !fail_next && !fail_drain);
        lv_obj_set_style_bg_color(screen, lv_color_hex(0x144272), 0);
        board_display_present_frame(display);
        refresh(display);
        complete_transfer();
        check_scene(physical, screen, piece);
    }

    // A local animation can be wider than the ordinary strip threshold.
    // Its old and new positions still fit together in the larger draw buffer.
    lv_obj_set_size(piece, 268, 110);
    lv_obj_set_pos(piece, 40, 100);
    refresh(display);
    complete_transfer();
    lv_area_t old;
    lv_obj_get_coords(piece, &old);
    lv_obj_set_pos(piece, 52, 106);
    lv_obj_update_layout(piece);
    lv_obj_get_coords(piece, &bounds);
    board_display_present_motion(screen, &old, &bounds);
    writes = panel_writes;
    refresh(display);
    assert(panel_writes == writes + 1 && window.x1 == 40 && window.x2 == 319 &&
           window.y1 == 100 && window.y2 == 215);
    complete_transfer();
    check_scene(physical, screen, piece);
}

static void test_strip_switch(lv_display_t *display)
{
    lv_display_set_flush_cb(display, flush_panel);
    lv_display_set_flush_wait_cb(display, wait_panel);
    check_inflight = true;
    lv_obj_t *screen = lv_display_get_screen_active(display);
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_t *piece = lv_obj_create(screen);
    lv_obj_remove_style_all(piece);
    lv_obj_set_pos(piece, 100, 100);
    lv_obj_set_size(piece, 200, 200);
    lv_obj_set_style_bg_opa(piece, LV_OPA_COVER, 0);
    lv_obj_update_layout(screen);
    lv_display_refr_timer(lv_display_get_refr_timer(display));

    for (int frame = 0; frame < 20; ++frame) {
        bool wide = (frame & 1) == 0;
        lv_flushes = 0;
        lv_obj_set_style_bg_color(wide ? screen : piece, lv_color_hex(frame * 77813), 0);
        lv_display_refr_timer(lv_display_get_refr_timer(display));
        assert(lv_flushes == (wide ? 14 : 1));
        // Leave the final transfer in flight over the next buffer size change.
    }
    // A navigation repaint under sustained DMA pressure can leave a strip
    // of the old page. Once memory returns, recover without another touch.
    complete_transfer();
    uint16_t old_middle = physical[(H / 2) * W];
    lv_obj_set_style_bg_color(screen, lv_color_hex(0xff3377), 0);
    starve_middle = true;
    lv_obj_invalidate(screen);
    lv_display_refr_timer(lv_display_get_refr_timer(display));
    complete_transfer();
    assert(physical[0] != old_middle && physical[(H / 2) * W] == old_middle);
    for (unsigned retry = 0; retry < 2; ++retry) {
        starve_middle = retry == 0;
        lv_tick_inc(110);
        lv_timer_handler();
        lv_display_refr_timer(lv_display_get_refr_timer(display));
        complete_transfer();
        if (starve_middle) assert(physical[(H / 2) * W] == old_middle);
    }
    check_scene(physical, screen, piece);

    test_page_presentation(display, screen, piece);
    test_adaptive_motion(display, screen, piece);
    complete_transfer();
    check_inflight = false;
}

static bool fail_brightness;
static unsigned brightness_writes;
static uint8_t brightness;

esp_err_t esp_lcd_panel_co5300_set_brightness(esp_lcd_panel_handle_t panel, uint8_t percent)
{
    (void)panel;
    assert(!pending); // Even the last asynchronous strip reached the glass.
    ++brightness_writes;
    if (fail_brightness) return ESP_FAIL;
    brightness = percent;
    return ESP_OK;
}

static void test_first_frame(lv_display_t *display)
{
    lv_obj_t *screen = lv_display_get_screen_active(display);
    lv_obj_clean(screen);
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    unsigned timers = timer_count();
    esp_lv_adapter_draw_bitmap_callbacks_t normal = registered;
    assert(board_display_set_brightness(65) == ESP_OK && !brightness_writes);
    board_display_reveal(display);
    assert(registered.custom_draw_bitmap != normal.custom_draw_bitmap);

    // A missing strip, a rejected transfer, a failed DMA barrier and a failed
    // brightness command must all recover without another user interaction.
    lv_flushes = 0;
    omit_flush = 2;
    refresh(display);
    assert(lv_flushes > 2 && !brightness_writes);
    omit_flush = 0;
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x113344), 0);
    starve_middle = true;
    refresh(display);
    assert(!brightness_writes);
    starve_middle = false;
    fail_drain = true;
    lv_tick_inc(110);
    lv_timer_handler();
    refresh(display);
    assert(!fail_drain && !brightness_writes);
    fail_brightness = true;
    lv_tick_inc(110);
    lv_timer_handler();
    refresh(display);
    assert(brightness_writes && !brightness);
    fail_brightness = false;
    assert(board_display_set_brightness(37) == ESP_OK && !brightness);
    lv_tick_inc(110);
    lv_timer_handler();
    refresh(display);
    assert(brightness == 37 && timer_count() == timers);
    assert(registered.custom_draw_bitmap == normal.custom_draw_bitmap);
    uint16_t color = lv_color_to_u16(lv_color_hex(0x113344));
    if (lv_display_get_color_format(display) == LV_COLOR_FORMAT_RGB565_SWAPPED)
        color = (uint16_t)(color << 8 | color >> 8);
    for (int i = 0; i < W * H; ++i) assert(physical[i] == color);
    assert(board_display_set_brightness(84) == ESP_OK && brightness == 84);
}

int main(int argc, char **argv)
{
    bool fallback = argc == 2 && !strcmp(argv[1], "--fallback");
    no_page = argc == 2 && !strcmp(argv[1], "--no-page-buffer");
    assert(argc == 1 || no_page || fallback);
    static uint16_t lv_buffer[2][STRIP];
    lv_init();
    lv_display_t *display = lv_display_create(W, H);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, lv_buffer[0], lv_buffer[1], sizeof(lv_buffer[0]), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_timer_pause(lv_display_get_refr_timer(display));
    lv_display_add_event_cb(display, invalidated, LV_EVENT_INVALIDATE_AREA, NULL);
    if (fallback) {
        test_setup_fallback(display);
        test_first_frame(display);
        lv_deinit();
        puts("Six default redraws matched the panel's byte order after shadow, packing and callback setup failures.");
        return 0;
    }
    board_display_optimize(display);
    memset(physical, 0xa5, sizeof(physical));
    memcpy(expected, physical, sizeof(expected));

    // Even when the initial pixels happen to equal the newly allocated shadow,
    // a partial first write must refresh the real panel.
    memset(input, 0x55, sizeof(input));
    assert(submit(display, 10, 4, 8, 2) == ESP_OK);
    for (int y = 0; y < H; y += 50) {
        int height = H - y < 50 ? H - y : 50;
        assert(submit(display, 0, y, W, height) == ESP_OK);
        assert(submit(display, 0, y, W, height) == ESP_ERR_NOT_ALLOWED);
    }

    input[3 * W + 5] = 0xf800;
    input[6 * W + 10] = 0x001f;
    assert(submit(display, 0, 8, W, 50) == ESP_OK);
    assert(window.x1 == 4 && window.x2 == 11 && window.y1 == 10 && window.y2 == 15);
    assert(submit(display, 0, 8, W, 50) == ESP_ERR_NOT_ALLOWED);

    // Keep the incoming stride while cropping top and bottom. DMA can borrow
    // the exact two live rows in this narrow subwindow until completion.
    memset(input, 0x55, 20 * 16 * sizeof(*input));
    memset(input + 4 * 20, 0x33, 2 * 20 * sizeof(*input));
    fail_next = true;
    assert(submit(display, 200, 80, 20, 16) == ESP_FAIL);
    assert(submit(display, 200, 80, 20, 16) == ESP_OK);
    assert(window.x1 == 200 && window.x2 == 219 && window.y1 == 84 && window.y2 == 85);
    assert(submitted_pixels == input + 4 * 20);
    // Recovery left these two partial rows uncertain. A full-width retry
    // establishes their shadow and also takes the contiguous transfer path.
    memcpy(input, physical + 84 * W, 2 * W * sizeof(*input));
    assert(submit(display, 0, 84, W, 2) == ESP_OK);
    assert(submitted_pixels == input);
    assert(submit(display, 0, 84, W, 2) == ESP_ERR_NOT_ALLOWED);

    // Rectangles of a different stride overlap old nonzero pixels and erase them.
    for (int i = 0; i < 12 * 8; ++i) input[i] = (uint16_t)(0x1200 + i);
    assert(submit(display, 4, 10, 12, 8) == ESP_OK);
    memset(input, 0, 12 * 8 * sizeof(*input));
    fail_next = true;
    assert(submit(display, 4, 10, 12, 8) == ESP_FAIL);
    unsigned before_retry = invalidations;
    lv_tick_inc(110);
    lv_timer_handler();
    assert(invalidations > before_retry);
    assert(submit(display, 4, 10, 12, 8) == ESP_OK);
    // A full-width strip makes uncertain rows known again after a transfer error.
    assert(submit(display, 0, 10, W, 8) == ESP_OK);
    assert(submit(display, 0, 10, W, 8) == ESP_ERR_NOT_ALLOWED);

    // The new draw buffer can reshape into one 220-square rolling piece.
    // Cover the packed stride, the asynchronous source lifetime and the full
    // screen reference after interrupted and overlapping variable-size writes.
    for (int i = 0; i < 220 * 220; ++i) input[i] = (uint16_t)(i + 1);
    assert(submit(display, 64, 40, 220, 220) == ESP_OK);
    assert(lv_area_get_width(&window) == 220 && lv_area_get_height(&window) == 220);
    assert(submit(display, 64, 40, 220, 220) == ESP_ERR_NOT_ALLOWED);
    assert(registered.custom_draw_bitmap(display, NULL, 8, 8, 8, 16, input, callback_ctx) == ESP_ERR_INVALID_ARG);

    test_partial_dma_failure(display);

    uint32_t seed = 0x5300;
    for (int frame = 0; frame < 4000; ++frame) {
        seed = seed * 1664525u + 1013904223u;
        int w = 2 + 2 * ((seed >> 8) % 120);
        int h = 2 + 2 * ((seed >> 16) % 120);
        int x = 2 * (seed % ((W - w) / 2 + 1));
        int y = 2 * ((seed >> 12) % ((H - h) / 2 + 1));
        for (int row = 0; row < h; ++row) {
            memcpy(input + row * w, physical + (y + row) * W + x, w * sizeof(*input));
        }
        // A sparse edit near a rectangle boundary exercises the rounding on
        // both axes. Retrying after failure must also erase stale edge pixels.
        input[(seed >> 3) % (w * h)] ^= 0xffff;
        if (frame % 47 == 0) {
            fail_next = true;
            assert(submit(display, x, y, w, h) == ESP_FAIL);
        }
        assert(submit(display, x, y, w, h) == ESP_OK);
        if (frame % 47 == 0) {
            for (int row = 0; row < h; row += 128) {
                int rows = h - row < 128 ? h - row : 128;
                memcpy(input, physical + (y + row) * W, rows * W * sizeof(*input));
                submit(display, 0, y + row, W, rows);
            }
        }
    }
    test_strip_switch(display);
    test_first_frame(display);
    puts("4,000 overlapping panel writes matched unfiltered pixels, including sparse edits, skipped frames and retries.");
    return 0;
}
