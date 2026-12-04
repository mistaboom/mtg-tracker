#pragma once
#include "dice_roll.h"
#include "lvgl.h"

// Create once per session. Keeping this screen retains the selected die.
lv_obj_t *dice_screen_create(dice_random_fn random_word);
// Let a roll land, but ignore new motion input behind a modal view.
void dice_screen_set_covered(bool covered);
