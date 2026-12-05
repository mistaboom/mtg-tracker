#pragma once

#include "battery.h"

// LVGL task. The return value asks the caller to consume KEY3 through release.
bool screen_timeout_service(uint8_t minutes, bool playing, bool key_down, battery_icon_t battery);
