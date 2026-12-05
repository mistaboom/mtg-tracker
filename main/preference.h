#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "font_catalog.h"
#include "theme_catalog.h"

// The native schema test extends this same catalog with two fixture rows.
#ifndef PREFERENCE_DEFINITIONS
#define PREFERENCE_DEFINITIONS "preferences.def"
#endif

enum { DEVICE_BRIGHTNESS_MIN = 10, DEVICE_BRIGHTNESS_MAX = 100, DEVICE_ECO_MAX = 30 };
enum {
#define PREFERENCE(symbol, id, ...) PREF_##symbol = id,
#include PREFERENCE_DEFINITIONS
#undef PREFERENCE
    PREF_COUNT = 0
#define PREFERENCE(...) + 1
#include PREFERENCE_DEFINITIONS
#undef PREFERENCE
};

enum {
    PREF_SHARED_COUNT = 0
#define PREFERENCE(symbol, id, key, def, check, shared, required, hook) + (shared)
#include PREFERENCE_DEFINITIONS
#undef PREFERENCE
};

// Inject the physical/UI outputs so the catalog also works in a headless instance.
typedef struct {
    bool (*set_theme)(uint8_t);
    bool (*set_brightness)(uint8_t);
    bool (*set_font)(uint8_t);
    bool (*set_radio)(uint8_t);
    bool (*set_motion)(uint8_t);
    bool (*set_timeout)(uint8_t);
} preference_outputs_t;

typedef struct {
    uint16_t id;
    const char *legacy_key; // NULL for preferences introduced after the group record.
    uint8_t default_value;
    bool (*valid)(uint8_t);
    bool shared, required_on_join;
    bool (*apply)(const preference_outputs_t *, uint8_t);
} preference_t;

const preference_t *pref_at(unsigned slot);
const preference_t *pref_find(uint16_t id);

// Shortcut steps are draft values. Only saving the underlying preference edits it.
uint8_t pref_restore_brightness(uint8_t saved);
uint8_t pref_next_brightness(uint8_t current, uint8_t restore);
uint8_t pref_next_theme(uint8_t current, uint8_t restore);
uint8_t pref_next_timeout(uint8_t current);
