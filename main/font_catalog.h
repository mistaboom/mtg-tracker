#pragma once
#include <stdbool.h>
#include <stdint.h>

// These IDs are stored and shared with group members. Keep their values stable.
enum {
    MTG_FONT_METAMORPHOUS = 0,
    MTG_FONT_CRIMSON_PRO,
    MTG_FONT_MONASPACE_KRYPTON,
    MTG_FONT_MONOSPACE,
    MTG_FONT_COUNT
};
#define MTG_FONT_DEFAULT MTG_FONT_METAMORPHOUS

static inline bool mtg_font_valid(uint8_t id)
{
    return id < MTG_FONT_COUNT;
}
