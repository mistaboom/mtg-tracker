#pragma once
#include "keyboard.h"
#include "ui_theme.h"

// Leave space for a full page of matches so typing never moves the grid.
enum { MTG_KEY_TOP = MTG_KEY_CONTENT_TOP + MATCH_PAGE * (MTG_ACTION_HEIGHT + MTG_KEY_GAP) };

// The apply callback navigates on success and returns an error message on failure.
typedef const char *(*entry_action_t)(const vocabulary_t *entry, unsigned action);
void keyboard_open(lv_obj_t *parent, const char *title, keyboard_pool_t pool,
                   entry_action_t apply, void (*cancel)(void));
// On the first page of an empty search, offer None in the unused Erase slot.
void keyboard_open_with_none(lv_obj_t *parent, const char *title, keyboard_pool_t pool,
                             entry_action_t apply, void (*cancel)(void), void (*none)(void));
void keyboard_draw(void);
void keyboard_refit(void);
// For selections that finish in another control. Closing restores the current search.
void keyboard_show_error(const char *message);

// Optional last row for layout switches, Space, Erase or the centered keypad zero.
// A null label leaves an empty cell.
typedef struct {
    const char *label;
    lv_event_cb_t click;
    intptr_t value;
} keyboard_key_t;

// Rows contain printable ASCII keys. Empty rows collapse.
void keyboard_key_grid(lv_obj_t *parent, int top, int bottom, const char *const rows[],
                       size_t count, lv_event_cb_t click, const keyboard_key_t extra[], int columns);
