#include "preference.h"
#include <stddef.h>

static bool pref_brightness_valid(uint8_t value)
{
    return value >= DEVICE_BRIGHTNESS_MIN && value <= DEVICE_BRIGHTNESS_MAX;
}

#define PREFERENCE(symbol, id, key, def, valid, scope, required, hook) \
    static bool apply_##symbol(const preference_outputs_t *out, uint8_t v) { return out->hook(v); }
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
