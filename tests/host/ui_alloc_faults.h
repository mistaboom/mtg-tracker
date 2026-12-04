#pragma once

#include "lvgl.h"

typedef enum {
    UI_ALLOC_CANVAS,
    UI_ALLOC_PAGE_BUFFER,
    UI_ALLOC_CANVAS_CLEANUP,
    UI_ALLOC_PICKER_PAGE,
    UI_ALLOC_PICKER_CLEANUP
} ui_alloc_fault_t;

// A NULL parent permits a run of startup canvas allocations across die cards.
void ui_alloc_decline(ui_alloc_fault_t kind, lv_obj_t *parent, unsigned times);
bool ui_alloc_declines_consumed(void);
