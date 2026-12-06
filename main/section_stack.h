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

// Descriptors live as long as the buttons. A hold reveals one of a hide
// track, highlighted sources, or a value. Taps retain the ordinary action.
typedef struct {
    lv_event_cb_t tap;
    bool counter;
    void (*hide)(void);
    void (*highlight)(int source);
    void (*value)(bool counter, char *text, size_t size);
} section_action_t;

void section_flag_attach(lv_obj_t *button, const section_action_t *action);
void section_flag_close(void);
// Return the available content edge. Temporary flags never reserve space.
int section_edit_button(const section_view_t *view, const section_action_t *action);
int section_base_controls(const section_view_t *view, const section_action_t actions[2]);

typedef struct {
    bool visible;
    void (*draw)(const section_view_t *view);
} section_item_t;

// The active panel takes at least half the height. Hidden items consume no space.
// A collapsed panel selects itself on tap. A vertical swipe starting there
// selects the preceding visible panel on swipe down or the following one on swipe up.
void section_stack_draw(lv_obj_t *parent, const section_item_t *items, size_t count,
                        size_t active, lv_event_cb_t expand);
