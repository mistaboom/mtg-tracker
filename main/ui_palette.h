#pragma once

#include "lvgl.h"
#include "theme_catalog.h"

typedef struct {
    lv_color_t background, accent, text, muted, surface, surface_pressed, accent_pressed, on_accent;
    lv_color_t battery_mint, battery_amber, battery_red;
    lv_color_t action_ink;   // Accent lettering stays readable on pressed controls.
    lv_color_t title;        // Bright title ink for tracker labels and edit controls.
    lv_color_t focused;      // Solid material shade for the expanded section.
    lv_color_t surface_tint; // Full-color material for shading the dice.
    lv_color_t tray_wall;    // Right wall and the label drawn over it.
    bool reverse_material;   // Increase light toward the background on a light theme.
} mtg_palette_t;

mtg_palette_t mtg_palette_for(mtg_theme_id_t id);

enum { MTG_FACE_SHADOW = 19, MTG_FACE_HIGHLIGHT = 67 };
// Shared face and tray lighting, from deepest shadow (0) to full light (128).
lv_color_t mtg_material_shade(const mtg_palette_t *palette, uint8_t light);
