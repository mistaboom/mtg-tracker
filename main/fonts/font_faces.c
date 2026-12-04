#include "font_faces.h"
#include "font_faces.inc"

const lv_font_t *mtg_font_face(uint8_t id, unsigned px)
{
    if (!mtg_font_valid(id)) id = MTG_FONT_DEFAULT;
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
        if (sizes[i] == px) return families[id].faces[i];
    return families[id].faces[0];
}

const char *mtg_font_name(uint8_t id)
{
    return families[mtg_font_valid(id) ? id : MTG_FONT_DEFAULT].source_name;
}
