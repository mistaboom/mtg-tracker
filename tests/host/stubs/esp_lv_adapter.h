#pragma once
#include "esp_lv_adapter_input.h"
#include "esp_err.h"
#include <stdint.h>
esp_err_t esp_lv_adapter_lock(int32_t timeout_ms);
void esp_lv_adapter_unlock(void);
#include "lvgl.h"
#include "esp_lcd_panel_ops.h"
typedef struct {
    esp_err_t (*custom_draw_bitmap)(lv_display_t *display, esp_lcd_panel_handle_t panel,
                                    int x1, int y1, int x2, int y2,
                                    const void *pixels, void *ctx);
} esp_lv_adapter_draw_bitmap_callbacks_t;
esp_err_t esp_lv_adapter_set_draw_bitmap_callbacks(lv_display_t *display,
                                                   const esp_lv_adapter_draw_bitmap_callbacks_t *callbacks,
                                                   void *ctx);
