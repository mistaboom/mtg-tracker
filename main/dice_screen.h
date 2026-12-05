#pragma once
#include "dice_roll.h"
#include "lvgl.h"

// Create once per session. Keeping this screen retains the selected die.
lv_obj_t *dice_screen_create(dice_random_fn random_word);
// Refit the live labels when a local or received font changes.
void dice_screen_refit(void);
// Apply the committed local or received choice without disturbing a tap roll.
void dice_screen_set_motion(bool enabled);
// Let a roll land, but ignore new motion input behind a modal view.
void dice_screen_set_covered(bool covered);
