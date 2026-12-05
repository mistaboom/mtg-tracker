#include "preference.h"
#include <stddef.h>

static bool pref_brightness_valid(uint8_t value)
{
    return value >= DEVICE_BRIGHTNESS_MIN && value <= DEVICE_BRIGHTNESS_MAX;
}

static bool pref_switch_valid(uint8_t value) { return value <= 1; }

static const uint8_t delays[] = {0, 2, 5, 10};

static bool pref_timeout_valid(uint8_t value)
{
    for (unsigned i = 0; i < sizeof(delays); ++i)
        if (value == delays[i]) return true;
    return false;
}

uint8_t pref_next_timeout(uint8_t current)
{
    for (unsigned i = 0; i + 1 < sizeof(delays); ++i)
        if (current == delays[i]) return delays[i + 1];
    return 0;
}

uint8_t pref_restore_brightness(uint8_t saved)
{
    return saved > DEVICE_ECO_MAX && pref_brightness_valid(saved) ? saved : DEVICE_BRIGHTNESS_MAX;
}

uint8_t pref_next_brightness(uint8_t current, uint8_t restore)
{
    if (current > DEVICE_ECO_MAX) return DEVICE_BRIGHTNESS_MIN;
    if (current < 20 && 20 < DEVICE_ECO_MAX) return 20;
    if (current < DEVICE_ECO_MAX) return DEVICE_ECO_MAX;
    return pref_restore_brightness(restore);
}

uint8_t pref_next_theme(uint8_t current, uint8_t restore)
{
    if (current != MTG_THEME_BLACKOUT_LOTUS) return MTG_THEME_BLACKOUT_LOTUS;
    return restore != MTG_THEME_BLACKOUT_LOTUS && mtg_theme_valid(restore) ? restore : MTG_THEME_DEFAULT;
}

#define PREFERENCE(symbol, id, key, def, valid, scope, required, hook) \
    static bool apply_##symbol(const preference_outputs_t *out, uint8_t v) { return out->hook && out->hook(v); }
#include PREFERENCE_DEFINITIONS
#undef PREFERENCE

static const preference_t preferences[PREF_COUNT] = {
#define PREFERENCE(symbol, id, key, def, check, scope, required, hook) \
    {id, key, def, check, scope, required, apply_##symbol},
#include PREFERENCE_DEFINITIONS
#undef PREFERENCE
};

const preference_t *pref_at(unsigned slot)
{
    return slot < PREF_COUNT ? &preferences[slot] : NULL;
}

const preference_t *pref_find(uint16_t id)
{
    // Duplicate persistent IDs are a build error.
    switch (id) {
#define PREFERENCE(symbol, value, ...) case value:
#include PREFERENCE_DEFINITIONS
#undef PREFERENCE
        for (unsigned i = 0; i < PREF_COUNT; ++i)
            if (preferences[i].id == id) return &preferences[i];
    }
    return NULL;
}
