#pragma once
#include <stdint.h>
#include "esp_lcd_panel_ops.h"
esp_err_t esp_lcd_panel_co5300_set_brightness(esp_lcd_panel_handle_t panel, uint8_t percent);
