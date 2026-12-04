#include "tracker_state.h"
#include <string.h>

static int32_t add_clamped(int32_t value, int delta, int32_t low, int32_t high)
{
    int64_t next = (int64_t)value + delta;
    if (next < low) return low;
    if (next > high) return high;
    return (int32_t)next;
}

bool tracker_valid_name(const char *name)
{
    if (!name || !*name) return false;
    for (unsigned i = 0; i < TRACKER_NAME_SIZE; ++i) {
        if (!name[i]) return true;
        if ((unsigned char)name[i] < 32 || (unsigned char)name[i] > 126) return false;
    }
    return false;
}

void tracker_reset(tracker_state_t *state)
{
    state->active = (tracker_record_t){.mode = TRACK_UNNAMED};
}

bool tracker_has_creature_sections(const tracker_record_t *record)
{
    return record->mode == TRACK_UNNAMED || record->mode == TRACK_CREATURE;
}

bool tracker_confirm_name(tracker_record_t *record, const char *name, tracker_mode_t mode)
{
    if (record->mode != TRACK_UNNAMED || (mode != TRACK_CREATURE && mode != TRACK_NONCREATURE) ||
        !tracker_valid_name(name)) return false;

    strcpy(record->name, name);
    record->mode = mode;
    if (!tracker_has_creature_sections(record)) {
        record->base_power = record->base_toughness = 0;
        record->power_modifier = record->toughness_modifier = 0;
        record->used = 0;
        memset(record->markers, 0, sizeof(record->markers));
    }
    return true;
}

bool tracker_adjust(tracker_state_t *state, int delta)
{
    int32_t *quantity = &state->active.quantity;
    int32_t next = add_clamped(*quantity, delta, 0, INT32_MAX);
    if (*quantity == next) return false;
    *quantity = next;
    return true;
}

int64_t tracker_total_power(const tracker_record_t *record)
{
    return (int64_t)record->base_power + record->power_modifier;
}

int64_t tracker_total_toughness(const tracker_record_t *record)
{
    return (int64_t)record->base_toughness + record->toughness_modifier;
}

bool tracker_set_base_stats(tracker_record_t *record, int32_t power, int32_t toughness)
{
    if (!tracker_has_creature_sections(record) ||
        (record->base_power == power && record->base_toughness == toughness)) return false;
    record->base_power = power;
    record->base_toughness = toughness;
    return true;
}

bool tracker_shift_pair(int32_t *power, int32_t *toughness, int dp, int dt)
{
    int32_t next_power = add_clamped(*power, dp, INT32_MIN, INT32_MAX);
    int32_t next_toughness = add_clamped(*toughness, dt, INT32_MIN, INT32_MAX);
    if (next_power == *power && next_toughness == *toughness) return false;
    *power = next_power;
    *toughness = next_toughness;
    return true;
}

bool tracker_shift_stats(tracker_record_t *record, int dp, int dt)
{
    return tracker_has_creature_sections(record) &&
           tracker_shift_pair(&record->power_modifier, &record->toughness_modifier, dp, dt);
}

static const char *skip_signed_number(const char *text)
{
    if (*text != '+' && *text != '-') return NULL;
    ++text;
    if (*text < '0' || *text > '9') return NULL;
    do { ++text; } while (*text >= '0' && *text <= '9');
    return text;
}

bool tracker_is_stat_modifier(const char *name)
{
    if (!name) return false;
    const char *separator = skip_signed_number(name);
    if (!separator || *separator != '/') return false;
    const char *end = skip_signed_number(separator + 1);
    return end && *end == '\0';
}

bool tracker_valid(const tracker_record_t *record)
{
    if (record->quantity < 0 || record->used > TRACKER_MARKERS) return false;
    switch (record->mode) {
    case TRACK_UNNAMED:
        if (record->name[0]) return false;
        break;
    case TRACK_NONCREATURE:
        if (record->used || record->base_power || record->base_toughness ||
            record->power_modifier || record->toughness_modifier) return false;
        // fall through
    case TRACK_CREATURE:
        if (!tracker_valid_name(record->name)) return false;
        break;
    default:
        return false;
    }
    for (unsigned i = 0; i < record->used; ++i) {
        const tracker_marker_t *marker = &record->markers[i];
        if (!tracker_valid_name(marker->name) || tracker_is_stat_modifier(marker->name) ||
            marker->kind > MARK_NUMBERED_ABILITY ||
            (marker->kind != MARK_NUMBERED_ABILITY && !marker->amount)) return false;
    }
    return true;
}

int tracker_find_marker(const tracker_record_t *record, const char *name, uint8_t kind)
{
    for (unsigned i = 0; i < record->used; ++i) {
        const tracker_marker_t *marker = &record->markers[i];
        if (marker->kind == kind && !strcmp(marker->name, name)) return (int)i;
    }
    return -1;
}

static bool add_marker(tracker_record_t *record, const char *name, uint8_t kind, uint16_t value)
{
    if (!tracker_has_creature_sections(record) || !tracker_valid_name(name) ||
        tracker_is_stat_modifier(name)) return false;

    int existing = kind == MARK_NUMBERED_ABILITY ? -1 : tracker_find_marker(record, name, kind);
    if (existing >= 0) {
        tracker_marker_t *marker = &record->markers[existing];
        if (value > UINT16_MAX - marker->amount) return false;
        marker->amount += value;
        return true;
    }
    if (record->used >= TRACKER_MARKERS) return false;
    tracker_marker_t *marker = &record->markers[record->used++];
    strcpy(marker->name, name);
    marker->kind = kind;
    marker->amount = value;
    return true;
}

bool tracker_add_marker(tracker_record_t *record, const char *name, uint8_t kind)
{
    return (kind == MARK_COUNTER || kind == MARK_ABILITY) && add_marker(record, name, kind, 1);
}

bool tracker_add_counters(tracker_record_t *record, const char *name, uint16_t amount)
{
    return amount && add_marker(record, name, MARK_COUNTER, amount);
}

bool tracker_add_numbered_ability(tracker_record_t *record, const char *name, uint16_t value)
{
    return add_marker(record, name, MARK_NUMBERED_ABILITY, value);
}

uint32_t tracker_marker_value(const tracker_record_t *record, unsigned index)
{
    if (index >= record->used) return 0;
    const tracker_marker_t *selected = &record->markers[index];
    if (selected->kind == MARK_NUMBERED_ABILITY) return selected->amount;
    uint32_t total = 0;
    for (unsigned i = 0; i < record->used; ++i) {
        const tracker_marker_t *m = &record->markers[i];
        if (m->kind != MARK_NUMBERED_ABILITY && !strcmp(m->name, selected->name)) total += m->amount;
    }
    return total;
}

bool tracker_set_marker_value(tracker_record_t *record, unsigned index, uint32_t value)
{
    if (index >= record->used) return false;
    tracker_marker_t *selected = &record->markers[index];
    if (selected->kind == MARK_NUMBERED_ABILITY) {
        if (value > UINT16_MAX) return false;
        if (value) selected->amount = (uint16_t)value;
        else tracker_remove_marker(record, index);
        return true;
    }

    uint32_t current = tracker_marker_value(record, index);
    if (value == current) return true;
    if (value > current) {
        // Grow an existing slot, keeping plain abilities plain even at capacity.
        int counter = tracker_find_marker(record, selected->name, MARK_COUNTER);
        tracker_marker_t *target = counter >= 0 ? &record->markers[counter] : selected;
        uint32_t extra = value - current;
        if (extra > (uint32_t)UINT16_MAX - target->amount) return false;
        target->amount += extra;
        return true;
    }

    // Match transfer priority. Removing a slot can move or erase the selected name.
    char name[TRACKER_NAME_SIZE];
    strcpy(name, selected->name);
    uint32_t remove = current - value;
    for (unsigned pass = 0; pass < 2 && remove; ++pass) {
        uint8_t kind = pass == 0 ? MARK_COUNTER : MARK_ABILITY;
        for (unsigned i = record->used; i-- && remove;) {
            tracker_marker_t *m = &record->markers[i];
            if (m->kind != kind || strcmp(m->name, name)) continue;
            if (remove < m->amount) {
                m->amount -= remove;
                return true;
            }
            remove -= m->amount;
            tracker_remove_marker(record, i);
        }
    }
    return true;
}

void tracker_remove_marker(tracker_record_t *record, unsigned index)
{
    if (index >= record->used) return;
    --record->used;
    memmove(&record->markers[index], &record->markers[index + 1],
            (record->used - index) * sizeof(record->markers[0]));
    record->markers[record->used] = (tracker_marker_t){0};
}

side_button_event_t side_button_update(side_button_t *button, bool pressed, uint32_t now)
{
    if (pressed != button->raw_pressed) {
        button->raw_pressed = pressed;
        button->raw_since = now;
    }
    if (pressed != button->stable_pressed &&
        (uint32_t)(now - button->raw_since) >= SIDE_BUTTON_DEBOUNCE_MS) {
        button->stable_pressed = pressed;
        if (!pressed) {
            if (button->fired) return SIDE_BUTTON_NONE;
            // Classify using the release edge even if the polling task missed
            // the exact hold deadline between its last sample and release.
            return (uint32_t)(button->raw_since - button->pressed_since) >= SIDE_BUTTON_HOLD_MS
                   ? SIDE_BUTTON_HOLD : SIDE_BUTTON_PRESS;
        }
        button->pressed_since = button->raw_since;
        button->fired = false;
    }
    if (pressed && button->stable_pressed && !button->fired &&
        (uint32_t)(now - button->pressed_since) >= SIDE_BUTTON_HOLD_MS) {
        button->fired = true;
        return SIDE_BUTTON_HOLD;
    }
    return SIDE_BUTTON_NONE;
}
