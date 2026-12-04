#include "theme_catalog.h"

// OLED swatches supply a light ink and a dark ground. Presets can also supply RGB literals.
enum {
    IVORY = 0xF8EBCB, IVORY_GROUND = 0x221E16,
    BLUE = 0x80BBFF, BLUE_GROUND = 0x0B1A31,
    ASH = 0xC2AFBE, ASH_GROUND = 0x17141B,
    RED = 0xFF9583, RED_GROUND = 0x2C1418,
    GREEN = 0x69E3A9, GREEN_GROUND = 0x08100D,
    SILVER = 0xD0D4D8, SILVER_GROUND = 0x151719,
    GOLD = 0xFFCA70, GOLD_GROUND = 0x251B0D,
    PURPLE = 0xCAA5FF, PURPLE_GROUND = 0x21132C,
    TURQUOISE = 0x5CE1BC, TURQUOISE_GROUND = 0x092520,
    LIME = 0xC1E979, LIME_GROUND = 0x182413,
    ORANGE = 0xFFAC68, ORANGE_GROUND = 0x30190E,
    INDIGO = 0xA5ABFF, INDIGO_GROUND = 0x141831,
    PINK = 0xFF93CC, PINK_GROUND = 0x2D1426,
    CYAN = 0x74DDF2, CYAN_GROUND = 0x09212C,
    YELLOW = 0xF4E87C, YELLOW_GROUND = 0x242210,
    LEAF = 0x88E390, LEAF_GROUND = 0x112414,
    AQUA = 0x74E4E4, AQUA_GROUND = 0x0E2427,
    IRIS = 0xAE9AF6, IRIS_GROUND = 0x201831,
};

typedef struct {
    const char *name, *detail;
    uint32_t families;
    mtg_theme_colors_t colors;
} preset_t;

#define IN(family) (1u << MTG_FAMILY_##family)
static const preset_t presets[] = {
#define MTG_PRESET(id, families, name, detail, accent, title, tint, bg) \
    [id] = {name, detail, families, {bg, accent, title, tint}},
#include "theme_presets.def"
#undef MTG_PRESET
};
#undef IN

static const mtg_theme_id_t picker_order[] = {
#define MTG_PRESET(id, ...) id,
#include "theme_presets.def"
#undef MTG_PRESET
};

_Static_assert(sizeof(presets) / sizeof(*presets) <= MTG_THEME_INVALID, "Theme IDs must fit in an NVS byte");
_Static_assert(MTG_FAMILY_COUNT <= 32, "Each family needs a bit in the preset mask");

static const struct { const char *name; mtg_theme_group_t group; } families[MTG_FAMILY_COUNT] = {
    [MTG_FAMILY_MONO] = {"Monochrome", MTG_GROUP_TOP},
    [MTG_FAMILY_MANA_MONO] = {"One color", MTG_GROUP_MAGIC},
    [MTG_FAMILY_GUILDS] = {"Two colors", MTG_GROUP_MAGIC},
    [MTG_FAMILY_TRIOS] = {"Three colors", MTG_GROUP_MAGIC},
    [MTG_FAMILY_ANALOGOUS] = {"Analogous", MTG_GROUP_HARMONIES},
    [MTG_FAMILY_SPLIT] = {"Split-complementary", MTG_GROUP_HARMONIES},
    [MTG_FAMILY_TRIADIC] = {"Triadic", MTG_GROUP_HARMONIES},
};

bool mtg_theme_valid(mtg_theme_id_t id)
{
    // Duplicate persistent IDs are a compile error. Gaps remain invalid,
    // so retiring a preset never renumbers a saved or shared selection.
    switch (id) {
#define MTG_PRESET(id, ...) case id:
#include "theme_presets.def"
#undef MTG_PRESET
        return true;
    default:
        return false;
    }
}

const char *mtg_theme_family_name(mtg_theme_family_t family)
{
    return (unsigned)family < MTG_FAMILY_COUNT ? families[family].name : "";
}

mtg_theme_group_t mtg_theme_family_group(mtg_theme_family_t family)
{
    return (unsigned)family < MTG_FAMILY_COUNT ? families[family].group : MTG_GROUP_TOP;
}

unsigned mtg_theme_family_size(mtg_theme_family_t family)
{
    if ((unsigned)family >= MTG_FAMILY_COUNT) return 0;
    unsigned count = 0;
    for (unsigned i = 0; i < MTG_THEME_COUNT; ++i)
        if (presets[picker_order[i]].families & (1u << family)) ++count;
    return count;
}

mtg_theme_id_t mtg_theme_family_at(mtg_theme_family_t family, unsigned index)
{
    if ((unsigned)family >= MTG_FAMILY_COUNT) return MTG_THEME_INVALID;
    for (unsigned i = 0; i < MTG_THEME_COUNT; ++i) {
        mtg_theme_id_t id = picker_order[i];
        if (presets[id].families & (1u << family)) {
            if (index == 0) return id;
            --index;
        }
    }
    return MTG_THEME_INVALID;
}

static const preset_t *preset(mtg_theme_id_t id)
{
    return &presets[mtg_theme_valid(id) ? id : MTG_THEME_DEFAULT];
}

const char *mtg_theme_name(mtg_theme_id_t id)
{
    return preset(id)->name;
}

const char *mtg_theme_detail(mtg_theme_id_t id)
{
    return preset(id)->detail;
}

mtg_theme_colors_t mtg_theme_colors(mtg_theme_id_t id)
{
    return preset(id)->colors;
}
