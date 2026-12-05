#pragma once

#include "battery.h"

// Start once after boot diagnostics on the initialized BSP bus.
void board_battery_start(void);
// Nonblocking snapshot. Also expires if the sampling worker stalls.
battery_icon_t board_battery_icon(void);
