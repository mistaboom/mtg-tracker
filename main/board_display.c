#include "board_display.h"
#include <string.h>
#include "esp_err.h"
#include "bsp/display.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "esp_lv_adapter.h"

static esp_lcd_panel_io_handle_t display_io;

// CO5300 accepts even origins and even extents. LVGL passes inclusive bounds.
static void round_panel_area(lv_area_t *area, void *ctx)
{
    (void)ctx;
    area->x1 &= ~1;
    area->y1 &= ~1;
    area->x2 |= 1;
    area->y2 |= 1;
}

#ifdef ESP_PLATFORM
#include "bsp/esp-bsp.h"
#include "esp_check.h"
#include "driver/spi_common.h"
#include "esp_lcd_co5300.h"

static esp_lcd_panel_handle_t display_panel;

esp_err_t board_display_set_brightness(uint8_t percent)
{
    // BSP 2.0.1 discards failed QSPI brightness writes. The CO5300 driver
    // reports the transfer result so the slider can roll back or retry.
    return esp_lcd_panel_co5300_set_brightness(display_panel, percent);
}

lv_display_t *board_display_start(void)
{
    // The adapter reshapes each partial draw buffer to the dirty rectangle.
    // 128 full-width rows fit a rolling die and its previous footprint in one
    // render and RAMWR. LCD_TE on J4 pin 3 has no MCU GPIO on this board.
    esp_lv_adapter_config_t adapter = ESP_LV_ADAPTER_DEFAULT_CONFIG();
    ESP_RETURN_ON_FALSE(esp_lv_adapter_init(&adapter) == ESP_OK, NULL, "display", "adapter init failed");
    // The BSP queues three chunks per panel window. Limit each to one DMA
    // descriptor (4,092 bytes) so Wi-Fi and a full repaint can coexist in
    // internal RAM. The panel still signals completion only on the last chunk.
    const bsp_display_config_t bus = {.max_transfer_sz = SPI_MAX_DMA_LEN};
    ESP_RETURN_ON_FALSE(bsp_display_new(&bus, &display_panel, &display_io) == ESP_OK, NULL, "display", "panel init failed");
    esp_lv_adapter_display_config_t config = {
        .panel = display_panel, .panel_io = display_io,
        .profile = {
            .interface = ESP_LV_ADAPTER_PANEL_IF_OTHER,
            .hor_res = BSP_LCD_H_RES, .ver_res = BSP_LCD_V_RES,
            .buffer_height = 128, .use_psram = true, .require_double_buffer = true,
        },
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_NONE,
        .te_sync = ESP_LV_ADAPTER_TE_SYNC_DISABLED(),
    };
    lv_display_t *display = esp_lv_adapter_register_display(&config);
    if (!display) {
        config.profile.buffer_height = 50; // Original BSP strip size.
        display = esp_lv_adapter_register_display(&config);
    }
    ESP_RETURN_ON_FALSE(display, NULL, "display", "draw buffers unavailable");
    ESP_RETURN_ON_FALSE(esp_lv_adapter_set_area_rounder_cb(display, round_panel_area, NULL) == ESP_OK,
                        NULL, "display", "panel area alignment unavailable");
    // Panel initialization sets full brightness. app_main applies the saved level.
    ESP_RETURN_ON_FALSE(esp_lv_adapter_start() == ESP_OK, NULL, "display", "adapter start failed");
    return display;
}
#endif

// Pixel values here are in the packed, wire-endian format supplied by the BSP.
static uint16_t *shadow;
enum { DAMAGE_ROWS = 36, DAMAGE_PIXELS = BSP_LCD_H_RES * DAMAGE_ROWS };
static uint16_t *transfer;
static uint16_t *page_buffer;
static uint8_t *resume_buffer;
static bool dma_unconfirmed;
static uint8_t *draw_buffers[2];
static bool wide_damage;
static size_t transfer_capacity;
static bool row_known[BSP_LCD_V_RES];
static lv_timer_t *retry_timer;
static lv_display_t *optimized_display;
// Requests expire at render start. Ordinary damage is the default, including
// the first refresh after a fling, snap, cancelled swipe or deleted widget.
typedef enum { DAMAGE, LOCAL_MOTION, MOVING_REGION, FULL_PAGE } presentation_t;
static presentation_t requested;
static lv_area_t requested_area;
static lv_area_t region;
static int region_rows = -1;
static bool page_in_flight;
static int gathered_rows = -1;

void board_display_present_frame(lv_display_t *display)
{
    if (!display || display != optimized_display) return;
    requested = FULL_PAGE;
    lv_obj_invalidate(lv_display_get_layer_top(display));
}

void board_display_present_region(lv_display_t *display, const lv_area_t *area)
{
    if (!display || display != optimized_display || requested == FULL_PAGE) return;
    lv_area_t clipped = {
        LV_MAX(0, area->x1), LV_MAX(0, area->y1),
        LV_MIN(BSP_LCD_H_RES - 1, area->x2), LV_MIN(BSP_LCD_V_RES - 1, area->y2),
    };
    if (clipped.x1 > clipped.x2 || clipped.y1 > clipped.y2) return;
    round_panel_area(&clipped, NULL);
    // If independent widgets move together, batch the largest one. LVGL
    // still draws all other damage, including unrelated live status changes.
    size_t pixels = lv_area_get_size(&clipped);
    if (requested != DAMAGE && pixels < lv_area_get_size(&requested_area)) return;
    requested_area = clipped;
    requested = pixels <= transfer_capacity ? LOCAL_MOTION : MOVING_REGION;
}

static void retry_later(void)
{
    // LVGL rejects invalidations during a flush. Retry after this refresh.
    if (lv_timer_get_paused(retry_timer)) {
        lv_timer_reset(retry_timer);
        lv_timer_resume(retry_timer);
    }
}

static esp_err_t send_window(esp_lcd_panel_handle_t panel, int x1, int y1,
                             int x2, int y2, const uint16_t *pixels)
{
    esp_err_t err = esp_lcd_panel_draw_bitmap(panel, x1, y1, x2, y2, pixels);
    // The SPI driver can enqueue initial chunks and then run out of DMA memory.
    // The final completion callback won't run. A no-command parameter transfer
    // drains those chunks. If that also fails, retry the drain before packing
    // another crop. The BSP copies PSRAM sources into driver-owned DMA memory.
    dma_unconfirmed = err != ESP_OK && esp_lcd_panel_io_tx_param(display_io, -1, NULL, 0) != ESP_OK;
    if (err != ESP_OK) retry_later();
    return err;
}

static void finish_frame(lv_event_t *event)
{
    (void)event;
    // A merged invalidation can bypass region gathering altogether. Only
    // an interrupted sequence has withheld pixels that need a fresh redraw.
    if (gathered_rows >= 0 || region_rows > 0) retry_later();
    gathered_rows = region_rows = -1;
}

static void note_damage(lv_event_t *event)
{
    const lv_area_t *area = lv_event_get_invalidated_area(event);
    if (lv_area_get_width(area) > BSP_LCD_H_RES / 2 && lv_area_get_size(area) > DAMAGE_PIXELS)
        wide_damage = true;
}

static void choose_strip_size(lv_event_t *event)
{
    lv_display_t *display = lv_event_get_target(event);
    if (gathered_rows >= 0 || region_rows > 0) retry_later();
    presentation_t mode = requested;
    requested = DAMAGE;
    gathered_rows = mode == FULL_PAGE ? 0 : -1;
    region_rows = mode == MOVING_REGION && page_buffer ? 0 : -1;
    region = requested_area;
    // Small ordinary strips keep sparse difference rectangles tight. Local
    // animation uses the full strip capacity to keep both silhouettes together.
    size_t pixels = wide_damage && mode == DAMAGE ? LV_MIN(transfer_capacity, DAMAGE_PIXELS) : transfer_capacity;
    wide_damage = false;
    if (!draw_buffers[1]) return;
    // A region may still be transmitting from the spare page. In that case
    // gather the first swipe into the shadow via strips, waiting at flush as
    // usual. Never hand an in-flight source to LVGL as a draw target.
    if (mode == FULL_PAGE && page_buffer && !page_in_flight && !dma_unconfirmed) {
        // LVGL switched away from the last submitted source. Save that free
        // strip to resume ordinary partial updates after the swipe.
        uint8_t *active = lv_display_get_buf_active(display)->data;
        if (!resume_buffer) resume_buffer = active;
        if (active != (uint8_t *)page_buffer) {
            lv_display_set_buffers(display, page_buffer, shadow, BSP_LCD_H_RES * BSP_LCD_V_RES * sizeof(*shadow),
                                   LV_DISPLAY_RENDER_MODE_PARTIAL);
        }
        return;
    }
    if (!resume_buffer && lv_display_get_draw_buf_size(display) == pixels * sizeof(uint16_t)) return;
    uint8_t *active = resume_buffer ? resume_buffer : lv_display_get_buf_active(display)->data;
    resume_buffer = NULL;
    uint8_t *other = active == draw_buffers[0] ? draw_buffers[1] : draw_buffers[0];
    if (active != draw_buffers[0] && active != draw_buffers[1]) return;
    lv_display_set_buffers(display, active, other, pixels * sizeof(uint16_t), LV_DISPLAY_RENDER_MODE_PARTIAL);
}

static void retry_refresh(lv_timer_t *timer)
{
    lv_timer_pause(timer);
    lv_display_t *display = lv_timer_get_user_data(timer);
    lv_obj_invalidate(lv_display_get_layer_top(display));
}

static bool strip_row_matches(const uint16_t *pixels, int width, int x, int y, int row)
{
    return row_known[y + row] &&
           memcmp(pixels + row * width, shadow + (y + row) * BSP_LCD_H_RES + x,
                  width * sizeof(*pixels)) == 0;
}

// Both ordinary crops and complete moving regions must leave the same shadow
// for the next stationary update. Partial rows cannot establish unknown margins.
static esp_err_t send_packed(esp_lcd_panel_handle_t panel, int x, int y, int width, int height,
                             const uint16_t *packed)
{
    esp_err_t err = send_window(panel, x, y, x + width, y + height, packed);
    if (err != ESP_OK) {
        memset(row_known + y, 0, height * sizeof(*row_known));
        return err;
    }
    uint16_t *dst = shadow + y * BSP_LCD_H_RES + x;
    if (width == BSP_LCD_H_RES) {
        memcpy(dst, packed, height * width * sizeof(*packed));
        memset(row_known + y, true, height * sizeof(*row_known));
    } else {
        for (int row = 0; row < height; ++row)
            memcpy(dst + row * BSP_LCD_H_RES, packed + row * width, width * sizeof(*packed));
    }
    return ESP_OK;
}

static esp_err_t draw_changed(lv_display_t *display, esp_lcd_panel_handle_t panel,
                              int x1, int y1, int x2, int y2, const void *color_map, void *ctx)
{
    (void)ctx;
    if (dma_unconfirmed) {
        esp_err_t err = esp_lcd_panel_io_tx_param(display_io, -1, NULL, 0);
        if (err != ESP_OK) {
            retry_later();
            return err;
        }
        dma_unconfirmed = false;
    }
    page_in_flight = false; // LVGL waited for the preceding transfer before this callback.
    if (!draw_buffers[1]) {
        uint8_t *active = lv_display_get_buf_active(display)->data;
        if (active != draw_buffers[0]) draw_buffers[1] = active;
    }
    if (gathered_rows >= 0) {
        if (resume_buffer && color_map == page_buffer && x1 == 0 && y1 == 0 &&
            x2 == BSP_LCD_H_RES && y2 == BSP_LCD_V_RES && lv_display_flush_is_last(display)) {
            // With two full pages, LVGL drew directly into the idle allocation.
            // Its rendered page becomes the new display shadow, even if a failed
            // transfer makes its contents uncertain until the retry.
            uint16_t *rendered = page_buffer;
            page_buffer = shadow;
            shadow = rendered;
            gathered_rows = -1;
            esp_err_t err = send_window(panel, 0, 0, x2, y2, rendered);
            memset(row_known, err == ESP_OK, sizeof(row_known));
            return err;
        }
        if (resume_buffer) {
            // Discard an unexpectedly reshaped frame. Nothing has been sent
            // from the new target, so both DMA and the previous image stay valid.
            memset(row_known, 0, sizeof(row_known));
            retry_later();
            return ESP_ERR_NOT_ALLOWED;
        }
        // LVGL waits for the previous asynchronous flush before entering this
        // callback. The other LVGL buffer can be rendered while SPI reads the
        // complete shadow, but only this callback can modify the shadow.
        if (x1 == 0 && x2 == BSP_LCD_H_RES && y1 == gathered_rows && y2 > y1 && y2 <= BSP_LCD_V_RES) {
            memcpy(shadow + y1 * BSP_LCD_H_RES, color_map, (y2 - y1) * BSP_LCD_H_RES * sizeof(*shadow));
            memset(row_known + y1, 0, (y2 - y1) * sizeof(*row_known));
            gathered_rows = y2;
            if (!lv_display_flush_is_last(display)) return ESP_ERR_NOT_ALLOWED;
            if (y2 == BSP_LCD_V_RES) {
                gathered_rows = -1;
                esp_err_t err = send_window(panel, 0, 0, BSP_LCD_H_RES, BSP_LCD_V_RES, shadow);
                if (err == ESP_OK) memset(row_known, true, sizeof(row_known));
                return err;
            }
        }
        // If the adapter interrupted or reshaped a full redraw, previously
        // collected rows are uncertain. Recover them on the next full repaint.
        if (gathered_rows > 0) retry_later();
        gathered_rows = -1;
    }
    if (x1 >= x2 || y1 >= y2) return ESP_ERR_INVALID_ARG;
    int width = x2 - x1;
    int height = y2 - y1;
    // The configured CO5300 uses even, exclusive bounds and one RGB565 strip.
    // Delegate other adapter blits (e.g. a larger direct blit) to the BSP.
    if (x1 < 0 || y1 < 0 || x2 > BSP_LCD_H_RES || y2 > BSP_LCD_V_RES ||
        ((x1 | y1 | x2 | y2) & 1) || (size_t)width * height > transfer_capacity) {
        memset(row_known, 0, sizeof(row_known));
        return send_window(panel, x1, y1, x2, y2, color_map);
    }

    // The spare page is large enough for any packed viewport. Only collect
    // its exact consecutive strips. A larger merged redraw or separate damage
    // elsewhere on the screen continues through ordinary difference cropping.
    if (region_rows >= 0 && x1 == region.x1 && x2 == region.x2 + 1 &&
        y1 == region.y1 + region_rows && y2 <= region.y2 + 1) {
        memcpy(page_buffer + region_rows * width, color_map, height * width * sizeof(*page_buffer));
        region_rows += height;
        if (y2 != region.y2 + 1) return ESP_ERR_NOT_ALLOWED;
        region_rows = -1;
        page_in_flight = true;
        return send_packed(panel, x1, region.y1, width, lv_area_get_height(&region), page_buffer);
    }
    // A trailing strip without its prefix also indicates an interrupted
    // gather (the adapter may have dropped the first flush altogether).
    if (region_rows > 0 || (region_rows == 0 && x1 == region.x1 && x2 == region.x2 + 1 &&
                            y1 > region.y1 && y2 == region.y2 + 1)) {
        region_rows = -1;
        retry_later();
    }

    const uint16_t *pixels = color_map;
    int top = 0, bottom = height, left = width, right = 0;
    while (top < bottom && strip_row_matches(pixels, width, x1, y1, top)) ++top;
    // The adapter releases LVGL's flush immediately when no SPI transfer is queued.
    if (top == bottom) return ESP_ERR_NOT_ALLOWED;
    while (bottom > top + 1 && strip_row_matches(pixels, width, x1, y1, bottom - 1)) --bottom;

    // Once the first and last dirty rows are known, interior pixels already
    // enclosed by the growing horizontal bounds need no further comparison.
    for (int y = top; y < bottom; ++y) {
        if (!row_known[y1 + y]) {
            left = 0;
            right = width;
            break;
        }
        const uint16_t *src = pixels + y * width;
        const uint16_t *old = shadow + (y1 + y) * BSP_LCD_H_RES + x1;
        if (left && memcmp(src, old, left * sizeof(*src)) != 0) {
            int x = 0;
            while (src[x] == old[x]) ++x;
            left = x;
        }
        if (right < width && memcmp(src + right, old + right, (width - right) * sizeof(*src)) != 0) {
            int x = width;
            while (src[x - 1] == old[x - 1]) --x;
            right = x;
        }
        if (left == 0 && right == width) break;
    }
    left &= ~1;
    top &= ~1;
    right = (right + 1) & ~1;
    bottom = (bottom + 1) & ~1;

    // A vertical crop is already packed. LVGL keeps its draw buffer alive
    // through the SPI done interrupt, just as in the adapter's default flush.
    int count = right - left;
    const uint16_t *packed = pixels + top * width;
    if (count != width) {
        // Use the existing PSRAM strip for every crop. Reserving a second
        // 36-row strip in internal RAM starved full-width SPI writes on joining
        // a group, including the redraws needed to recover the missing rows.
        for (int y = top; y < bottom; ++y)
            memcpy(transfer + (y - top) * count, pixels + y * width + left, count * sizeof(*pixels));
        packed = transfer;
    }
    return send_packed(panel, x1 + left, y1 + top, count, bottom - top, packed);
}

void board_display_optimize(lv_display_t *display)
{
#ifdef ESP_PLATFORM
    // Render in the panel's byte order to avoid a conversion on every flush.
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565_SWAPPED);
#endif
    size_t bytes = lv_display_get_draw_buf_size(display);
    transfer_capacity = bytes / sizeof(*transfer);
    shadow = heap_caps_malloc(BSP_LCD_H_RES * BSP_LCD_V_RES * sizeof(*shadow),
                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    transfer = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    retry_timer = lv_timer_create(retry_refresh, 100, display);
    if (retry_timer) lv_timer_pause(retry_timer);
    const esp_lv_adapter_draw_bitmap_callbacks_t callbacks = {.custom_draw_bitmap = draw_changed};
    if (shadow && transfer && retry_timer &&
        esp_lv_adapter_set_draw_bitmap_callbacks(display, &callbacks, NULL) == ESP_OK) {
        // Optional. With a single full page the renderer gathers ordinary strips.
        page_buffer = heap_caps_malloc(BSP_LCD_H_RES * BSP_LCD_V_RES * sizeof(*page_buffer),
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        optimized_display = display;
        draw_buffers[0] = lv_display_get_buf_active(display)->data;
        lv_display_add_event_cb(display, note_damage, LV_EVENT_INVALIDATE_AREA, NULL);
        lv_display_add_event_cb(display, choose_strip_size, LV_EVENT_RENDER_START, NULL);
        lv_display_add_event_cb(display, finish_frame, LV_EVENT_RENDER_READY, NULL);
        lv_obj_invalidate(lv_display_get_screen_active(display));
        ESP_LOGI("display", "Changed-pixel transfers enabled");
        return;
    }
    heap_caps_free(shadow);
    heap_caps_free(transfer);
    if (retry_timer) lv_timer_delete(retry_timer);
    ESP_LOGW("display", "Using standard panel transfers");
}
