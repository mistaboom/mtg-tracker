#pragma once
#include <stdbool.h>
#include <stdint.h>

enum {
    SIDE_BUTTON_DEBOUNCE_MS = 30,
    SIDE_BUTTON_HOLD_MS = 1000, TRACKER_SERVICE_PERIOD_MS = 20,
    TRACKER_NAME_SIZE = 80, TRACKER_MARKERS = 12,
};

typedef enum { TRACK_UNNAMED, TRACK_CREATURE, TRACK_NONCREATURE } tracker_mode_t;
enum { MARK_COUNTER, MARK_ABILITY, MARK_NUMBERED_ABILITY };

typedef struct {
    char name[TRACKER_NAME_SIZE];
    uint16_t amount; // Copies of an ordinary ability or counter, or a numbered ability's parameter.
    uint8_t kind;
} tracker_marker_t;

// The transfer service checkpoints this model with its receipts.
// Each modifier is the net adjustment
// from counters on one creature, independent of its base stats and quantity.
typedef struct {
    int32_t quantity;
    int32_t base_power, base_toughness;
    int32_t power_modifier, toughness_modifier;
    tracker_mode_t mode;
    uint8_t used;
    char name[TRACKER_NAME_SIZE];
    tracker_marker_t markers[TRACKER_MARKERS];
} tracker_record_t;

typedef struct {
    tracker_record_t active;
} tracker_state_t;

void tracker_reset(tracker_state_t *state);
bool tracker_valid_name(const char *name);
bool tracker_valid(const tracker_record_t *record);
bool tracker_confirm_name(tracker_record_t *record, const char *name, tracker_mode_t mode);
bool tracker_has_creature_sections(const tracker_record_t *record);
bool tracker_adjust(tracker_state_t *state, int delta);
int64_t tracker_total_power(const tracker_record_t *record);
int64_t tracker_total_toughness(const tracker_record_t *record);
bool tracker_set_base_stats(tracker_record_t *record, int32_t power, int32_t toughness);
bool tracker_shift_pair(int32_t *power, int32_t *toughness, int dp, int dt);
bool tracker_shift_stats(tracker_record_t *record, int dp, int dt);

bool tracker_is_stat_modifier(const char *name);
int tracker_find_marker(const tracker_record_t *record, const char *name, uint8_t kind);
bool tracker_add_marker(tracker_record_t *record, const char *name, uint8_t kind);
bool tracker_add_counters(tracker_record_t *record, const char *name, uint16_t amount);
// Each numbered ability occupies its own slot, even when two instances have the same value.
bool tracker_add_numbered_ability(tracker_record_t *record, const char *name, uint16_t value);
// Each pill edits one slot. Zero removes it. Changing an ordinary entry's
// kind merges into an existing matching slot only if the full amount fits.
bool tracker_edit_marker(tracker_record_t *record, unsigned index, uint32_t value, uint8_t kind);
uint32_t tracker_marker_value(const tracker_record_t *record, unsigned index);
bool tracker_set_marker_value(tracker_record_t *record, unsigned index, uint32_t value);
void tracker_remove_marker(tracker_record_t *record, unsigned index);

typedef struct {
    bool raw_pressed, stable_pressed, fired;
    uint32_t raw_since, pressed_since;
} side_button_t;

// True only on a debounced edge. raw_since records the edge time.
bool side_button_sample(side_button_t *button, bool pressed, uint32_t now);
typedef enum { SIDE_BUTTON_NONE, SIDE_BUTTON_PRESS, SIDE_BUTTON_HOLD } side_button_event_t;
side_button_event_t side_button_update(side_button_t *button, bool pressed, uint32_t now);
