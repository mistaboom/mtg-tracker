#pragma once
#include <stddef.h>
#include "esp_err.h"

typedef void *esp_lcd_panel_io_handle_t;
esp_err_t esp_lcd_panel_io_del(esp_lcd_panel_io_handle_t io);
esp_err_t esp_lcd_panel_io_tx_param(esp_lcd_panel_io_handle_t io, int command,
                                    const void *params, size_t size);
esp_err_t esp_lcd_panel_io_rx_param(esp_lcd_panel_io_handle_t io, int command,
                                    void *params, size_t size);
