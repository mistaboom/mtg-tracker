#pragma once
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include <stdint.h>

typedef struct esp_lcd_touch_s *esp_lcd_touch_handle_t;
typedef struct {
    uint16_t x_max, y_max;
    int rst_gpio_num, int_gpio_num;
    struct { unsigned reset : 1, interrupt : 1; } levels;
    struct { unsigned swap_xy : 1, mirror_x : 1, mirror_y : 1; } flags;
} esp_lcd_touch_config_t;
esp_err_t esp_lcd_touch_del(esp_lcd_touch_handle_t touch);
typedef struct {
    uint8_t track_id;
    uint16_t x, y, strength;
} esp_lcd_touch_point_data_t;

esp_err_t esp_lcd_touch_read_data(esp_lcd_touch_handle_t touch);
esp_err_t esp_lcd_touch_get_data(esp_lcd_touch_handle_t touch, esp_lcd_touch_point_data_t *data,
                                 uint8_t *count, uint8_t capacity);
