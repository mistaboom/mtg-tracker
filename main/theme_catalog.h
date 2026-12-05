#pragma once

#include <stdbool.h>
#include <stdint.h>

// A saved theme is identified independently of its position in the picker.
typedef uint8_t mtg_theme_id_t;
enum {
    MTG_THEME_DEFAULT = 0, MTG_THEME_BLACKOUT_LOTUS = 37, MTG_THEME_INVALID = UINT8_MAX,
    MTG_THEME_COUNT = 0
#define MTG_PRESET(...) + 1
#include "theme_presets.def"
#undef MTG_PRESET
};

typedef enum {
    MTG_FAMILY_MONO, MTG_FAMILY_MANA_MONO, MTG_FAMILY_GUILDS, MTG_FAMILY_TRIOS,
    MTG_FAMILY_ANALOGOUS, MTG_FAMILY_SPLIT, MTG_FAMILY_TRIADIC, MTG_FAMILY_COUNT
} mtg_theme_family_t;

typedef enum { MTG_GROUP_TOP, MTG_GROUP_MAGIC, MTG_GROUP_HARMONIES } mtg_theme_group_t;

bool mtg_theme_valid(mtg_theme_id_t id);
mtg_theme_group_t mtg_theme_family_group(mtg_theme_family_t family);
const char *mtg_theme_family_name(mtg_theme_family_t family);
unsigned mtg_theme_family_size(mtg_theme_family_t family);
mtg_theme_id_t mtg_theme_family_at(mtg_theme_family_t family, unsigned index);
const char *mtg_theme_name(mtg_theme_id_t id);
const char *mtg_theme_detail(mtg_theme_id_t id);

typedef struct {
    uint32_t background, accent, title, surface_tint;
} mtg_theme_colors_t;

mtg_theme_colors_t mtg_theme_colors(mtg_theme_id_t id);
