#pragma once
#include "driver/i2c_master.h"
enum { BSP_LCD_TOUCH_RST = 40, BSP_LCD_TOUCH_INT = 11, CONFIG_BSP_I2C_CLK_SPEED_HZ = 400000 };
esp_err_t bsp_i2c_init(void);
i2c_master_bus_handle_t bsp_i2c_get_handle(void);
