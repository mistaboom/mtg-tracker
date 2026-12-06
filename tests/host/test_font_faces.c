#include "fonts/font_faces.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static lv_font_glyph_dsc_t glyph(const lv_font_t *face, uint32_t cp)
{
    lv_font_glyph_dsc_t g;
    assert(lv_font_get_glyph_dsc(face, &g, cp, 0));
    assert(!g.is_placeholder && g.resolved_font == face && g.adv_w > 0);
    if (cp != ' ') {
        assert(g.box_w && g.box_h && lv_font_get_glyph_static_bitmap(&g));
        assert(g.ofs_y >= -face->base_line);
        assert(g.ofs_y + g.box_h <= face->line_height - face->base_line);
    }
    return g;
}

static void check_metrics(unsigned id, unsigned px)
{
    const lv_font_t *face = mtg_font_face(id, px);
    const lv_font_t *reference = mtg_font_face(MTG_FONT_DEFAULT, px);
    bool mono = id == MTG_FONT_MONASPACE_KRYPTON || id == MTG_FONT_MONOSPACE;
    assert(face->line_height == reference->line_height && face->base_line == reference->base_line);

    lv_font_glyph_dsc_t zero = glyph(face, '0');
    for (unsigned cp = ' '; cp <= '~'; ++cp) {
        bool digit = cp >= '0' && cp <= '9';
        if (px > 80 && !digit && cp != '+' && cp != '-' && cp != '/') continue;
        lv_font_glyph_dsc_t g = glyph(face, cp);
        if (mono) assert(g.adv_w == zero.adv_w);
        if (digit) assert(g.adv_w == zero.adv_w && g.box_h == zero.box_h && g.ofs_y == zero.ofs_y);
        if (digit || cp == '/') assert(g.box_h == glyph(reference, cp).box_h);
        if (cp == 'H' || cp == 'x') {
            int height = glyph(reference, cp).box_h;
            int difference = abs((int)g.box_h - height);
            assert(difference <= 2 || 10 * difference <= height);
        }
    }
    lv_font_glyph_dsc_t multiply = glyph(face, 0xd7);
    if (mono) assert(multiply.adv_w == zero.adv_w);

    if (px <= 80) {
        // Every text face shares the same stack bitmap at its own size.
        lv_font_glyph_dsc_t stack;
        assert(lv_font_get_glyph_dsc(face, &stack, 0xe000, 0));
        assert(!stack.is_placeholder && stack.resolved_font == reference);
        assert(stack.box_w == px && stack.box_h && lv_font_get_glyph_static_bitmap(&stack));
        assert(stack.ofs_y >= -face->base_line);
        assert(stack.ofs_y + stack.box_h <= face->line_height - face->base_line);
        lv_point_t size;
        lv_text_get_size(&size, MTG_SYMBOL_COUNTER, face, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
        assert(size.x == stack.adv_w);
    }

    if (px == 136 || px == 192) {
        // A common power/toughness pair fits beside the expanded controls.
        lv_point_t size;
        lv_text_get_size(&size, "3/3", face, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
        assert(size.x > 0 && size.x <= (px == 192 ? 380 : 304));
    }
}

int main(void)
{
    static const char *names[] = {"Metamorphous", "Crimson Pro", "Monaspace Krypton", "Monospace"};
    static const unsigned sizes[] = {16, 24, 32, 40, 48, 64, 80, 88, 136, 192};
    assert(MTG_FONT_COUNT == sizeof(names) / sizeof(names[0]));
    assert(!mtg_font_valid(MTG_FONT_COUNT) && !mtg_font_valid(UINT8_MAX));
    assert(!strcmp(mtg_font_name(UINT8_MAX), names[MTG_FONT_DEFAULT]));
    for (unsigned id = 0; id < MTG_FONT_COUNT; ++id) {
        assert(mtg_font_valid(id) && !strcmp(mtg_font_name(id), names[id]));
        assert(mtg_font_face(id, 27) == mtg_font_face(id, 16));
        for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
            unsigned px = sizes[i];
            const lv_font_t *face = mtg_font_face(id, px);
            assert(face && (!i || face != mtg_font_face(id, 16)));
            for (unsigned other = 0; other < id; ++other)
                assert(face != mtg_font_face(other, px));
            assert(mtg_font_face(UINT8_MAX, px) == mtg_font_face(MTG_FONT_DEFAULT, px));
            check_metrics(id, px);
        }
    }
}
