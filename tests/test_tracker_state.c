#include "tracker_state.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static void assert_unnamed(const tracker_state_t *state)
{
    const tracker_record_t *record = &state->active;
    assert(tracker_valid(record) && record->mode == TRACK_UNNAMED);
    assert(!record->name[0] && !record->used && record->quantity == 0);
    assert(record->base_power == 0 && record->base_toughness == 0);
    assert(record->power_modifier == 0 && record->toughness_modifier == 0);
    assert(tracker_has_creature_sections(record));
}

static void test_paper_card(void)
{
    tracker_state_t state;
    tracker_reset(&state);
    assert_unnamed(&state);
    tracker_record_t *record = &state.active;
    assert(tracker_add_marker(record, "Flying", MARK_ABILITY));
    assert(tracker_set_base_stats(record, 1, 1));
    assert(tracker_shift_stats(record, 1, 1));
    assert(tracker_shift_stats(record, 1, 1));
    assert(record->base_power == 1 && record->base_toughness == 1);
    assert(record->power_modifier == 2 && record->toughness_modifier == 2);
    assert(tracker_total_power(record) == 3 && tracker_total_toughness(record) == 3);
    assert(tracker_shift_stats(record, 0, -3));
    assert(tracker_total_power(record) == 3 && tracker_total_toughness(record) == 0);
    assert(tracker_set_base_stats(record, 4, 3));
    assert(!tracker_set_base_stats(record, 4, 3));
    assert(record->power_modifier == 2 && record->toughness_modifier == -1);
    assert(tracker_adjust(&state, 2) && record->quantity == 2);
    assert(tracker_confirm_name(record, "Goblin Warrior", TRACK_CREATURE));
    assert(tracker_total_power(record) == 6 && tracker_total_toughness(record) == 2 && record->quantity == 2);
    assert(record->used == 1 && !strcmp(record->markers[0].name, "Flying"));
    assert(!strcmp(record->name, "Goblin Warrior") && tracker_has_creature_sections(record));
    assert(record->mode == TRACK_CREATURE && tracker_valid(record));
    assert(!tracker_confirm_name(record, "Merfolk", TRACK_CREATURE));
    assert(!tracker_confirm_name(record, "Treasure", TRACK_NONCREATURE));
    assert(!strcmp(record->name, "Goblin Warrior") && record->used == 1);
    tracker_reset(&state);
    assert_unnamed(&state);
}

static void test_noncreature(void)
{
    tracker_state_t state;
    tracker_reset(&state);
    tracker_record_t *record = &state.active;
    assert(tracker_adjust(&state, 10));
    assert(tracker_add_marker(record, "Deathtouch", MARK_COUNTER));
    assert(tracker_set_base_stats(record, 10, 1));
    assert(tracker_shift_stats(record, -10, -1));
    assert(tracker_confirm_name(record, "Treasure", TRACK_NONCREATURE));
    assert(record->quantity == 10 && !record->used && tracker_valid(record));
    assert(!tracker_has_creature_sections(record) && !strcmp(record->name, "Treasure"));
    assert(!tracker_add_marker(record, "Flying", MARK_ABILITY));
    assert(!tracker_add_numbered_ability(record, "Absorb", 1));
    assert(!tracker_set_base_stats(record, 1, 1));
    assert(!tracker_shift_stats(record, 1, 1));
    assert(!tracker_confirm_name(record, "Rabbit", TRACK_CREATURE));
    assert(tracker_adjust(&state, -1) && record->quantity == 9);
    tracker_reset(&state);
    assert_unnamed(&state);
}

static void test_numeric_bounds(void)
{
    tracker_state_t state;
    tracker_reset(&state);
    tracker_record_t *record = &state.active;
    assert(!tracker_adjust(&state, -1));
    assert(tracker_adjust(&state, INT_MAX) && record->quantity == INT32_MAX);
    assert(!tracker_adjust(&state, 10));
    assert(tracker_adjust(&state, INT_MIN) && record->quantity == 0);
    assert(tracker_valid(record) && !tracker_adjust(&state, -10));
    assert(tracker_shift_stats(record, -1, -10));
    assert(record->power_modifier == -1 && record->toughness_modifier == -10);
    assert(tracker_shift_stats(record, 1, 0));
    assert(tracker_shift_stats(record, INT_MAX, INT_MIN));
    assert(record->power_modifier == INT32_MAX && record->toughness_modifier == INT32_MIN);
    assert(tracker_set_base_stats(record, INT32_MAX, INT32_MIN));
    assert(tracker_total_power(record) == 2 * (int64_t)INT32_MAX);
    assert(tracker_total_toughness(record) == 2 * (int64_t)INT32_MIN);
    assert(!tracker_shift_stats(record, 10, -10));
    assert(tracker_shift_stats(record, 10, 1) && record->toughness_modifier == INT32_MIN + 1);
}

static void test_markers(void)
{
    tracker_state_t state;
    tracker_reset(&state);
    tracker_record_t *record = &state.active;
    assert(tracker_add_marker(record, "Deathtouch", MARK_ABILITY));
    assert(tracker_add_marker(record, "Deathtouch", MARK_ABILITY) && record->used == 1);
    assert(tracker_add_marker(record, "Deathtouch", MARK_COUNTER));
    assert(tracker_find_marker(record, "Deathtouch", MARK_COUNTER) == 1);
    assert(tracker_add_marker(record, record->markers[0].name, MARK_COUNTER));
    assert(record->used == 2 && record->markers[1].amount == 2 && record->markers[0].amount == 2);
    tracker_remove_marker(record, 0);
    assert(tracker_find_marker(record, "Deathtouch", MARK_COUNTER) == 0);
    assert(tracker_find_marker(record, "Deathtouch", MARK_ABILITY) < 0);
    tracker_remove_marker(record, record->used);
    assert(record->used == 1 && record->markers[0].amount == 2);
    for (unsigned i = record->used; i < TRACKER_MARKERS; ++i) {
        char name[20];
        snprintf(name, sizeof(name), "Marker %u", i);
        assert(tracker_add_marker(record, name, MARK_COUNTER));
    }
    assert(!tracker_add_marker(record, "Extra", MARK_COUNTER));
    assert(tracker_add_marker(record, "Marker 1", MARK_COUNTER));
    record->markers[1].amount = UINT16_MAX;
    assert(!tracker_add_marker(record, "Marker 1", MARK_COUNTER));
    // A full marker list cannot interfere with direct P/T adjustments.
    assert(tracker_shift_stats(record, 1, 1) && record->power_modifier == 1 && record->toughness_modifier == 1);
    assert(tracker_valid(record));
}

static void test_marker_values(void)
{
    tracker_record_t r = {0};
    assert(!tracker_set_marker_value(&r, 0, 1) && !tracker_marker_value(&r, 0));
    assert(tracker_add_counters(&r, "Flying", UINT16_MAX));
    assert(tracker_add_numbered_ability(&r, "Flying", 7));
    assert(tracker_add_marker(&r, "Flying", MARK_ABILITY));
    assert(tracker_marker_value(&r, 0) == UINT16_MAX && tracker_marker_value(&r, 2) == 1);
    tracker_record_t before = r;
    assert(!tracker_edit_marker(&r, 2, 1, MARK_COUNTER)); // Merge would overflow.
    assert(!tracker_edit_marker(&r, 1, 7, MARK_COUNTER)); // A parameter isn't a count.
    assert(!tracker_edit_marker(&r, 2, 1, MARK_NUMBERED_ABILITY));
    assert(!tracker_set_marker_value(&r, 0, UINT32_MAX));
    assert(!memcmp(&before, &r, sizeof(r)));
    assert(tracker_set_marker_value(&r, 0, 2));
    assert(tracker_set_marker_value(&r, 2, 3) && r.markers[0].amount == 2);
    assert(tracker_edit_marker(&r, 0, 4, MARK_ABILITY));
    assert(r.used == 2 && r.markers[1].kind == MARK_ABILITY && r.markers[1].amount == 7);
    assert(tracker_edit_marker(&r, 1, 9, MARK_COUNTER));
    assert(r.markers[1].kind == MARK_COUNTER && r.markers[1].amount == 9);
    assert(tracker_set_marker_value(&r, 1, 0));
    assert(r.used == 1 && r.markers[0].kind == MARK_NUMBERED_ABILITY && r.markers[0].amount == 7);

    assert(tracker_add_marker(&r, "Ward", MARK_ABILITY));
    while (r.used < TRACKER_MARKERS) assert(tracker_add_numbered_ability(&r, "Absorb", 1));
    assert(tracker_set_marker_value(&r, 1, UINT16_MAX) && tracker_valid(&r));
    assert(r.markers[1].kind == MARK_ABILITY && tracker_marker_value(&r, 1) == UINT16_MAX);
    assert(!tracker_add_marker(&r, "Ward", MARK_ABILITY));
    assert(!tracker_set_marker_value(&r, 1, UINT16_MAX + 1u));
    assert(tracker_set_marker_value(&r, 1, 5) && tracker_marker_value(&r, 1) == 5);
    assert(tracker_set_marker_value(&r, 1, 0) && r.used == TRACKER_MARKERS - 1 && tracker_valid(&r));
    assert(tracker_add_marker(&r, "Ward", MARK_ABILITY));
    r.markers[r.used - 1].amount = 0;
    assert(!tracker_valid(&r));
}

static void test_invalid_entries(void)
{
    tracker_state_t state;
    tracker_reset(&state);
    tracker_record_t *record = &state.active;
    char long_name[TRACKER_NAME_SIZE + 1];
    memset(long_name, 'x', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';
    assert(!tracker_confirm_name(record, long_name, TRACK_CREATURE));
    assert(!tracker_confirm_name(record, "", TRACK_NONCREATURE));
    assert(!tracker_confirm_name(record, "A\nB", TRACK_CREATURE));
    assert(!tracker_confirm_name(record, "A", TRACK_UNNAMED));
    assert(!tracker_add_marker(record, long_name, MARK_COUNTER));
    assert(!tracker_add_marker(record, "", MARK_ABILITY));
    assert(!tracker_add_marker(record, "Absorb", MARK_NUMBERED_ABILITY));
    assert(!tracker_add_marker(record, "Counter", MARK_NUMBERED_ABILITY + 1));
    assert(!tracker_add_numbered_ability(record, long_name, 1));
    assert(!tracker_add_numbered_ability(record, "", 1));
    const char *modifiers[] = {"+1/+1", "-1/-1", "+10/-22"};
    for (unsigned i = 0; i < sizeof(modifiers) / sizeof(*modifiers); ++i) {
        assert(tracker_is_stat_modifier(modifiers[i]));
        assert(!tracker_add_marker(record, modifiers[i], MARK_COUNTER));
        assert(!tracker_add_marker(record, modifiers[i], MARK_ABILITY));
        assert(!tracker_add_numbered_ability(record, modifiers[i], 1));
    }
    assert(!tracker_is_stat_modifier("+1/") && !tracker_is_stat_modifier("+1/+2 extra"));
    assert(!tracker_is_stat_modifier("+/-2") && !tracker_is_stat_modifier("Flying"));
    assert_unnamed(&state);
    long_name[TRACKER_NAME_SIZE - 1] = '\0';
    assert(tracker_confirm_name(record, long_name, TRACK_CREATURE));
    assert(tracker_valid(record));
    memset(record->name, 'x', sizeof(record->name));
    assert(!tracker_valid(record));
}

static void test_numbered_abilities(void)
{
    tracker_state_t state;
    tracker_reset(&state);
    tracker_record_t *record = &state.active;
    assert(tracker_add_marker(record, "Absorb", MARK_ABILITY));
    assert(tracker_add_numbered_ability(record, "Absorb", 2));
    assert(tracker_add_numbered_ability(record, "Absorb", 1));
    assert(tracker_add_numbered_ability(record, "Absorb", 1));
    assert(record->used == 4 && record->markers[0].kind == MARK_ABILITY);
    assert(record->markers[1].kind == MARK_NUMBERED_ABILITY && record->markers[1].amount == 2);
    assert(!tracker_set_marker_value(record, record->used, 0));
    assert(!tracker_set_marker_value(record, 3, UINT16_MAX + 1u));
    assert(tracker_set_marker_value(record, 3, 0));
    assert(record->used == 3 && record->markers[0].amount == 1 && record->markers[2].amount == 1);
    // Previously saved zero parameters remain readable and can be removed.
    assert(tracker_add_numbered_ability(record, "Absorb", 0));
    assert(tracker_confirm_name(record, "Rabbit", TRACK_CREATURE) && tracker_valid(record));
    assert(tracker_set_marker_value(record, 3, 0));
    assert(record->used == 3 && record->markers[1].amount == 2 && record->markers[2].amount == 1);

    for (unsigned i = record->used; i < TRACKER_MARKERS; ++i)
        assert(tracker_add_numbered_ability(record, "Absorb", UINT16_MAX));
    assert(!tracker_add_numbered_ability(record, "Absorb", 1));
    assert(tracker_set_marker_value(record, 2, UINT16_MAX));
    assert(record->markers[2].amount == UINT16_MAX && tracker_valid(record));
}

static void test_button(void)
{
    side_button_t button = {0};
    // Contact bounce before a press or release must not create extra events.
    assert(side_button_update(&button, true, 10) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, false, 20) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, true, 30) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, true, 60) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, false, 200) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, true, 210) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, false, 220) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, false, 250) == SIDE_BUTTON_PRESS);
    assert(side_button_update(&button, false, 260) == SIDE_BUTTON_NONE);

    assert(side_button_update(&button, true, 300) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, true, 330) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, true, 1299) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, true, 1300) == SIDE_BUTTON_HOLD);
    assert(side_button_update(&button, true, 5000) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, false, 5010) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, true, 5020) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, false, 6010) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, false, 6040) == SIDE_BUTTON_NONE);

    // A release sampled at the hold threshold must never also prompt for reset.
    assert(side_button_update(&button, true, 6100) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, true, 6130) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, false, 7100) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, false, 7130) == SIDE_BUTTON_HOLD);
    assert(side_button_update(&button, false, 7200) == SIDE_BUTTON_NONE);

    button = (side_button_t){0};
    assert(side_button_update(&button, true, UINT32_MAX - 500) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, true, UINT32_MAX - 470) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, true, 498) == SIDE_BUTTON_NONE);
    assert(side_button_update(&button, true, 499) == SIDE_BUTTON_HOLD);
}

int main(void)
{
    test_paper_card();
    test_noncreature();
    test_numeric_bounds();
    test_markers();
    test_marker_values();
    test_numbered_abilities();
    test_invalid_entries();
    test_button();
    puts("tracker_state: all tests passed");
}
