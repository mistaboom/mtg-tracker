#pragma once

#include "battery.h"

// Start once after boot diagnostics on the initialized BSP bus.
void board_battery_start(void);
// Nonblocking snapshot. Also expires if the sampling worker stalls.
battery_icon_t board_battery_icon(void);
// Available even when the normal play icon is hidden. Returns -1 without a
// fresh, validated reading. Optional charging output refers to the same poll.
int board_battery_percent(bool *charging);
