#pragma once

#include <stdbool.h>
#include <stdint.h>

// Install the startup input barrier before releasing the display lock.
void update_ui_refresh(void);
// Run after transfer processing on the LVGL owner. A transfer can preempt
// a prompt, including between a press and its release.
void update_ui_service(uint32_t now);
bool update_ui_active(void);
