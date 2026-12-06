#pragma once

#include "driver/i2c_master.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { AXP2101_ADDRESS = 0x34, AXP2101_ID = 0x4a, POWER_TIMEOUT_MS = 10 };

i2c_master_dev_handle_t power_attach(i2c_master_bus_handle_t bus, uint8_t address);
// Failed transactions may return partial data. Replace it with ff for the boot record.
bool power_read(i2c_master_dev_handle_t device, uint8_t reg, uint8_t *out, size_t count);
// True means the PMIC acknowledged the request. Power can disappear during the write.
bool board_power_off(void);
