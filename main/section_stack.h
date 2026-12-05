#pragma once
#include "ui_theme.h"
#include <stdbool.h>
#include <stddef.h>

// Content coordinates are local to the panel and exclude the outer screen margins.
typedef struct {
    lv_obj_t *panel;
    int width, top, bottom;
    bool expanded;
    size_t index;
    const struct section_navigation *navigation;
} section_view_t;

// Place the shared edit control on the right. Returns the exclusive content
// edge to its left, including a gap. A tap sends the section index to on_edit.
int section_edit_button(const section_view_t *view, lv_event_cb_t on_edit);
// Collapsed sections keep the pencil. Expanded sections label both actions.
// For stats, pass two output boxes for the base and counter values. Pass NULL
// for abilities. Returns the exclusive right edge for the section content.
int section_base_controls(const section_view_t *view, lv_event_cb_t base, lv_event_cb_t counter,
                          mtg_label_box_t *values);

typedef struct {
    bool visible;
    void (*draw)(const section_view_t *view);
} section_item_t;

// The active panel takes at least half the height. Hidden items consume no space.
// A collapsed panel selects itself on tap. A vertical swipe starting there
// selects the preceding visible panel on swipe down or the following one on swipe up.
void section_stack_draw(lv_obj_t *parent, const section_item_t *items, size_t count,
                        size_t active, lv_event_cb_t expand);
