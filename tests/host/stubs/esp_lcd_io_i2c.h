#pragma once
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"

typedef struct {
    uint32_t dev_addr, scl_speed_hz;
    size_t control_phase_bytes;
    unsigned dc_bit_offset;
    int lcd_cmd_bits, transaction_timeout_ms;
    struct { unsigned disable_control_phase : 1; } flags;
} esp_lcd_panel_io_i2c_config_t;
esp_err_t esp_lcd_new_panel_io_i2c(i2c_master_bus_handle_t bus, const esp_lcd_panel_io_i2c_config_t *config,
                                   esp_lcd_panel_io_handle_t *io);
