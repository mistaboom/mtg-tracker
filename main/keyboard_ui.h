#pragma once
#include "keyboard.h"
#include "lvgl.h"

// The apply callback navigates on success and returns an error message on failure.
typedef const char *(*entry_action_t)(const vocabulary_t *entry, unsigned action);
void keyboard_open(lv_obj_t *parent, const char *title, keyboard_pool_t pool,
                   entry_action_t apply, void (*cancel)(void));
void keyboard_draw(void);
// For selections that finish in another control. Back restores the current search.
void keyboard_show_error(const char *message);

// Share the game keyboard's fitted touch grid with unrestricted text entry.
// Rows contain distinct printable ASCII keys. Empty rows collapse.
void keyboard_key_grid(lv_obj_t *parent, int top, int bottom, const char *const rows[],
                       size_t count, lv_event_cb_t click);
