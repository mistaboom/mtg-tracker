#pragma once
#include "ui_theme.h"
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    NUMBER_PICKER_CONFIRM,
    NUMBER_PICKER_CANCEL,
    NUMBER_PICKER_ALTERNATE
} number_picker_result_t;

typedef void (*number_picker_result_cb_t)(number_picker_result_t result, int32_t value, void *context);

typedef struct {
    const char *title;
    const char *confirm_label;
    const char *alternate_label; // Optional additional action, e.g. "No number".
    int32_t minimum, maximum, initial;
    number_picker_result_cb_t on_result;
    void *context;
    bool tap_adjust; // Use upper/lower count taps and holds in place of step buttons.
} number_picker_config_t;

// Replace a page's contents with a draft integer editor. The result callback
// handles navigation and decides whether to commit the value. Context, when
// supplied, must remain valid until the picker closes. Bounds are inclusive.
// Returns false if the controls cannot fit. On failure the previous contents stay in place.
bool number_picker_open(lv_obj_t *parent, const number_picker_config_t *config);

// Change a live picker's bound after an inventory update. Keep the draft
// unless it now exceeds the bound. Pass the same parent as number_picker_open.
void number_picker_set_maximum(lv_obj_t *parent, int32_t maximum);

// Build the same touch editor for a compound value. Attach its gesture to
// the returned surface and populate number. The footer sends a picker result
// as event user data. The parent must be empty and have its layout resolved.
lv_obj_t *number_editor_create(lv_obj_t *parent, const char *title, const char *confirm_label,
                               lv_event_cb_t done, mtg_label_box_t *number);
