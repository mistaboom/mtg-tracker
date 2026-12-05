#pragma once

#include "lvgl.h"

// The draft lives for a visit, including confirmation, redraw and overlay
// restoration. Scope applies to the wireless key only.
void power_page_enter(void (*redraw)(void), void (*back)(void), void (*settings)(void), bool delivery);
uint8_t power_page_theme(void);
bool power_page_brightness_preview(void);
// Poll after the radio service tick. True means the editor returned to its caller.
bool power_page_finish_enable(void);
bool power_page_changed(void);
// Return the editor list so redraws can preserve its scroll position.
lv_obj_t *power_page_draw(lv_obj_t *screen);
