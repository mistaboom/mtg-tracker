#pragma once
#include "lvgl.h"

// A page whose appearance changes with displacement must stay live during
// that transition. The effect receives its absolute distance from rest in
// pixels, including zero on completion, cancellation or a change of neighbor.
typedef void (*page_slide_effect_t)(int32_t distance, int32_t width);
typedef page_slide_effect_t (*page_slide_effect_for_t)(lv_obj_t *page, lv_obj_t *neighbor);

// prepare may populate an inactive neighbor or veto a transition before
// its first preview. Neither callback owns the gesture or its animation.
void page_slide_init(lv_obj_t *left, lv_obj_t *center, lv_obj_t *right,
                     bool (*prepare)(lv_obj_t *from, lv_obj_t *to), page_slide_effect_for_t effect_for);
// Plain pages inherit cropped transfers during horizontal motion. Mark pages
// with dense artwork to keep the entire transition in one panel window.
void page_slide_prefer_full_frame(lv_obj_t *page);
// The page that will remain visible if the current gesture or animation ends now.
lv_obj_t *page_slide_target(void);
// Resolve a released swipe before a side-button dialog interrupts its animation.
void page_slide_finish(void);
// Interrupt input for a modal view. Consume held touches through release.
void page_slide_interrupt(void);
// A page changed, possibly outside its exposed portion. Active widgets still
// invalidate their own visible damage. The navigator repaints inactive pages.
void page_slide_invalidate_page(lv_obj_t *page);
// Shared changes (e.g. a theme change) affect both pages.
void page_slide_invalidate_snapshot(void);
