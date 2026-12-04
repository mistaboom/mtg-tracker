#pragma once
#include "tracker_state.h"

// A creature can have one paired modifier type in addition to all its markers.
// A dedicated quantity uses no marker slots.
enum { COUNTER_TYPES = TRACKER_MARKERS + 1 };
typedef struct {
    char name[TRACKER_NAME_SIZE];
    uint32_t amount;
} counter_item_t;

typedef struct {
    uint8_t used;
    counter_item_t items[COUNTER_TYPES];
} counter_list_t;

typedef enum { COUNTER_OK, COUNTER_INVALID, COUNTER_STACK, COUNTER_FULL } counter_result_t;

// Per object, including on stacks. Names match tracker marker keys exactly.
// A zero count means the object has no eligible backing item of this type.
uint32_t counter_available(const tracker_record_t *record, const char *name);
void counter_inventory(const tracker_record_t *record, counter_list_t *out);

// Nonempty, distinct, positive entries with well-formed counter names.
bool counter_selection_valid(const counter_list_t *selection);

// Preflight the entire selection before changing anything. COUNTER_STACK asks
// the player to separate a creature first. A dedicated quantity is never a stack.
counter_result_t counter_take(tracker_record_t *record, const counter_list_t *selection);
counter_result_t counter_give(tracker_record_t *record, const counter_list_t *selection);
