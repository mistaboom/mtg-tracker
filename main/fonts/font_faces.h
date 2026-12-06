#pragma once
#include "font_catalog.h"
#include "lvgl.h"

// U+E000 is the tracker counter stack in every text face.
#define MTG_SYMBOL_COUNTER "\uE000"

// Unknown IDs select the default family. Unsupported sizes use 16 px in the selected family.
// The 88, 136 and 192 px faces contain only digits and the symbols used with them.
const lv_font_t *mtg_font_face(uint8_t id, unsigned px);
// The original typeface each tracker bitmap set was derived from.
const char *mtg_font_name(uint8_t id);
