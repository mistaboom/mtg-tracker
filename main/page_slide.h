#pragma once
#include "lvgl.h"

// prepare may populate an inactive neighbor or veto a transition before
// its first preview. Neither callback owns the gesture or its animation.
void page_slide_init(lv_obj_t *left, lv_obj_t *center, lv_obj_t *right,
                     bool (*prepare)(lv_obj_t *from, lv_obj_t *to));
// The page that will remain visible if the current gesture or animation ends now.
lv_obj_t *page_slide_target(void);
// Resolve a released swipe before a side-button dialog interrupts its animation.
void page_slide_finish(void);
// Interrupt input for a modal view. Consume held touches through release.
void page_slide_interrupt(void);
// A peer can recolor the neighboring page while a gesture is in progress.
void page_slide_invalidate_snapshot(void);
