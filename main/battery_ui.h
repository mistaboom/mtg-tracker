#pragma once

#include "battery.h"

// Call on the LVGL task. The same symbol stays in place across screens and dialogs.
void battery_ui_update(battery_icon_t icon);
