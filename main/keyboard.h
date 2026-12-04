#pragma once
#include "tracker_state.h"
#include <stddef.h>

enum {
    VOC_QUANTITY = 1, VOC_CREATURE = 2, VOC_ABILITY = 4, VOC_COUNTER = 8,
    VOC_CREATURE_ABILITY = 16, VOC_CREATURE_COUNTER = 32,
    // Properties of an ability. Pool projections return only selectable actions.
    VOC_ABILITY_NUMBER = 64, VOC_ABILITY_OPTIONAL_NUMBER = 128
};
typedef struct { const char *name; uint8_t actions; } vocabulary_t;
extern const vocabulary_t vocabulary[];
extern const size_t vocabulary_count;

// A projection returns the actions available for an entry, or zero to omit it.
// The same pool drives results, completion, the keyboard grid and selection.
typedef struct {
    const vocabulary_t *entries;
    size_t count;
    unsigned (*actions_for)(const vocabulary_t *entry);
    // A preferred origin resolves ambiguous markers; zero lets the player choose.
    unsigned preferred_action;
} keyboard_pool_t;

keyboard_pool_t keyboard_names(void);
keyboard_pool_t keyboard_abilities(bool creature);
unsigned keyboard_actions_for_name(keyboard_pool_t pool, const char *name);

enum { MATCH_PAGE = 2 };
typedef struct {
    keyboard_pool_t pool;
    size_t offset;
    char typed[TRACKER_NAME_SIZE];
    // A contiguous run of automatically inserted characters is one Erase step.
    bool auto_filled[TRACKER_NAME_SIZE];
    const vocabulary_t *preview;
} keyboard_t;

typedef struct {
    size_t total;
    size_t common_length;
    const vocabulary_t *page[MATCH_PAGE];
    bool next[128];
} matches_t;

void keyboard_search(const keyboard_t *k, matches_t *m);
bool keyboard_type(keyboard_t *k, char key);
void keyboard_back(keyboard_t *k);
