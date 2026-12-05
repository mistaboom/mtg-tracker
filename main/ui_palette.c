#include "ui_palette.h"
#include <math.h>

static float linear_channel(float x)
{
    return x <= 0.04045f ? x / 12.92f : powf((x + 0.055f) / 1.055f, 2.4f);
}

static float luminance(lv_color_t color)
{
    // Judge colors at the precision actually shown by the RGB565 display.
    static float rb[32], green[64];
    if (green[63] == 0) {
        for (unsigned i = 0; i < 32; ++i) rb[i] = linear_channel(i / 31.0f);
        for (unsigned i = 0; i < 64; ++i) green[i] = linear_channel(i / 63.0f);
    }
    uint16_t rgb = lv_color_to_u16(color);
    return 0.2126f * rb[rgb >> 11] + 0.7152f * green[(rgb >> 5) & 63] + 0.0722f * rb[rgb & 31];
}

// Leave a little room for RGB565 expansion and rounding on the panel.
static const float text_contrast = 4.55f;

static float contrast(float a, float b)
{
    return (fmaxf(a, b) + 0.05f) / (fminf(a, b) + 0.05f);
}

// Keep the seed unchanged whenever it is readable. Otherwise move just far
// enough toward the contrasting end of the same tint to survive panel rounding.
static lv_color_t readable(lv_color_t ink, lv_color_t ground, lv_color_t pole)
{
    float lum = luminance(ground);
    bool lighter = luminance(pole) > lum;
    float target = lighter ? (lum + 0.05f) * text_contrast - 0.05f : (lum + 0.05f) / text_contrast - 0.05f;
    float ink_light = luminance(ink);
    if (lighter ? ink_light >= target : ink_light <= target) return ink;
    int lo = 0, hi = 255;
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        float light = luminance(lv_color_mix(pole, ink, mid));
        if (lighter ? light >= target : light <= target) hi = mid;
        else lo = mid;
    }
    return lv_color_mix(pole, ink, hi);
}

static lv_color_t ink_pole(lv_color_t ground)
{
    float lum = luminance(ground);
    return contrast(1, lum) >= contrast(0, lum) ? lv_color_white() : lv_color_black();
}

static lv_color_t hardest_backing(lv_color_t ink, lv_color_t a, lv_color_t b)
{
    float light = luminance(ink);
    return contrast(light, luminance(a)) < contrast(light, luminance(b)) ? a : b;
}

lv_color_t mtg_material_shade(const mtg_palette_t *palette, uint8_t light)
{
    uint8_t amount = palette->reverse_material ? 128 - light : light;
    return lv_color_mix(palette->surface_tint, palette->background, amount);
}

// A saturated blend can cross a panel color boundary on just one channel.
// Check the actual shades behind the face markings, side title and lower
// wall caption once when selecting a theme, outside the animation loop.
static lv_color_t tray_backing(mtg_palette_t *p, lv_color_t pole)
{
    p->reverse_material = luminance(p->surface_tint) < luminance(p->background);
    lv_color_t worst = p->background;
    for (unsigned light = MTG_FACE_SHADOW; light <= 94; ++light)
        worst = hardest_backing(pole, worst, mtg_material_shade(p, light));
    return worst;
}

mtg_palette_t mtg_palette_for(mtg_theme_id_t id)
{
    mtg_theme_colors_t seeds = mtg_theme_colors(id);
    lv_color_t bg = lv_color_hex(seeds.background);
    lv_color_t pole = ink_pole(bg);
    mtg_palette_t p = {
        .background = bg,
        .surface_tint = readable(lv_color_hex(seeds.surface_tint), bg, pole)
    };
    lv_color_t tray = tray_backing(&p, pole);
    if (contrast(luminance(pole), luminance(tray)) < text_contrast) {
        // A midtone background may need its material to shade away from the
        // foreground. Tint the ground itself so every channel moves in the
        // same direction, including at individual RGB565 rounding boundaries.
        lv_color_t backing = lv_color_eq(pole, lv_color_white()) ? lv_color_black() : lv_color_white();
        p.surface_tint = lv_color_mix(bg, backing, 24);
        tray = tray_backing(&p, pole);
    }
    p.tray_wall = mtg_material_shade(&p, 64);
    p.surface = lv_color_mix(p.surface_tint, bg, 48);
    p.surface_pressed = lv_color_mix(p.surface_tint, bg, 64);
    p.focused = lv_color_mix(p.surface, bg, LV_OPA_70);

    lv_color_t panels = hardest_backing(pole, bg, p.focused);
    lv_color_t buttons = hardest_backing(pole, p.surface, p.surface_pressed);
    lv_color_t controls = hardest_backing(pole, panels, buttons);
    // Preserve the status hues on both the page and the expanded play panel.
    bool light = lv_color_eq(pole, lv_color_black());
    p.battery_mint = readable(lv_color_hex(light ? 0x087455 : 0x79c6a5), panels, pole);
    p.battery_amber = readable(lv_color_hex(light ? 0x975600 : 0xe5af58), panels, pole);
    p.battery_red = readable(lv_color_hex(light ? 0xbb2338 : 0xff606a), panels, pole);
    lv_color_t title = lv_color_hex(seeds.title);
    p.title = readable(lv_color_mix(title, pole, 224), controls, pole);
    p.text = readable(lv_color_mix(pole, title, 220), hardest_backing(pole, controls, tray), pole);
    p.muted = readable(lv_color_mix(title, pole, 180), controls, pole);
    p.accent = readable(lv_color_hex(seeds.accent), panels, pole);
    p.action_ink = readable(p.accent, controls, pole);
    p.on_accent = readable(bg, p.accent, ink_pole(p.accent));
    p.accent_pressed = readable(lv_color_mix(bg, p.accent, 48), p.on_accent, p.accent);
    return p;
}
