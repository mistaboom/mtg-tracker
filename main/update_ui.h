#pragma once

#include <stdbool.h>
#include <stdint.h>

// Sample KEY3 once at startup. Later presses cannot re-arm the hold.
void update_ui_begin(bool side_held);
void update_ui_refresh(void);
// Run after transfer processing on the LVGL owner. A transfer can preempt
// a prompt, including between a press and its release.
void update_ui_service(uint32_t now, bool side_held);
// Open the same guarded choices for a saved Next power-on update. Local
// activation needs no radio. Returns false while a handoff has priority.
bool update_ui_revisit(void);
bool update_ui_active(void);
bool update_ui_starting(void);
