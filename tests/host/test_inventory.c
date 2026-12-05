#include "counter_inventory.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void unchanged(tracker_record_t *r, const counter_list_t *list,
                      counter_result_t take, counter_result_t give)
{
    tracker_record_t before = *r;
    assert(counter_take(r, list) == take && !memcmp(r, &before, sizeof(before)));
    assert(counter_give(r, list) == give && !memcmp(r, &before, sizeof(before)));
}

static void keywords(void)
{
    tracker_record_t r = {0}, destination = {0};
    assert(tracker_confirm_name(&r, "Bird", TRACK_CREATURE));
    r.quantity = 1;
    assert(tracker_add_marker(&r, "Ward", MARK_ABILITY));
    assert(tracker_add_numbered_ability(&r, "Absorb", 7));
    assert(tracker_add_marker(&r, "Flying", MARK_ABILITY));
    assert(tracker_add_marker(&r, "Shield", MARK_COUNTER));
    assert(tracker_add_marker(&r, "Flying", MARK_COUNTER));
    assert(tracker_add_marker(&r, "Flying", MARK_COUNTER));
    assert(tracker_add_marker(&r, "House rule", MARK_COUNTER));
    assert(tracker_set_base_stats(&r, 4, 5));

    counter_list_t pills;
    counter_inventory(&r, &pills);
    assert(pills.used == 3);
    assert(!strcmp(pills.items[0].name, "Shield") && pills.items[0].amount == 1);
    assert(!strcmp(pills.items[1].name, "Flying") && pills.items[1].amount == 2);
    assert(!strcmp(pills.items[2].name, "House rule") && pills.items[2].amount == 1);
    assert(!counter_available(&r, "Bird") && !counter_available(&r, "Ward"));

    counter_list_t fly = {1, {{"Flying", 1}}};
    assert(counter_take(&r, &fly) == COUNTER_OK);
    assert(tracker_find_marker(&r, "Flying", MARK_ABILITY) >= 0);
    assert(r.markers[tracker_find_marker(&r, "Flying", MARK_COUNTER)].amount == 1);
    assert(counter_take(&r, &fly) == COUNTER_OK);
    assert(tracker_find_marker(&r, "Flying", MARK_COUNTER) < 0);
    assert(!counter_available(&r, "Flying") && counter_take(&r, &fly) == COUNTER_INVALID);
    assert(tracker_find_marker(&r, "Flying", MARK_ABILITY) >= 0);
    counter_inventory(&r, &pills);
    assert(counter_take(&r, &pills) == COUNTER_OK);
    assert(r.used == 3 && r.markers[1].amount == 7 && r.quantity == 1);
    assert(tracker_add_marker(&destination, "Flying", MARK_ABILITY));
    assert(counter_give(&destination, &pills) == COUNTER_OK);
    assert(counter_give(&destination, &fly) == COUNTER_OK);
    assert(destination.used == 4 && counter_available(&destination, "Flying") == 1);
    assert(tracker_find_marker(&destination, "Flying", MARK_COUNTER) >= 0);
    assert(tracker_find_marker(&destination, "House rule", MARK_COUNTER) >= 0);
    assert(tracker_valid(&destination) && tracker_valid(&r));
}

static void ability_copies(void)
{
    tracker_record_t r = {0};
    assert(tracker_add_marker(&r, "Ward", MARK_ABILITY));
    assert(tracker_set_marker_value(&r, 0, 5));
    assert(!counter_available(&r, "Ward"));
    assert(tracker_add_marker(&r, "Flying", MARK_ABILITY));
    assert(tracker_set_marker_value(&r, 1, 4));
    assert(tracker_add_numbered_ability(&r, "Flying", 7));
    assert(tracker_add_counters(&r, "Flying", 2));
    counter_list_t list;
    counter_inventory(&r, &list);
    assert(list.used == 1 && !strcmp(list.items[0].name, "Flying") && list.items[0].amount == 2);
    list.items[0].amount = 3;
    tracker_record_t before = r;
    assert(counter_take(&r, &list) == COUNTER_INVALID && !memcmp(&before, &r, sizeof(r)));
    list.items[0].amount = 2;
    assert(counter_take(&r, &list) == COUNTER_OK);
    assert(r.used == 3 && r.markers[1].kind == MARK_ABILITY && r.markers[1].amount == 4);
    assert(r.markers[2].kind == MARK_NUMBERED_ABILITY && r.markers[2].amount == 7);
    assert(!counter_available(&r, "Flying") && tracker_valid(&r));
}

static void modifiers_and_stacks(void)
{
    tracker_record_t r = {.base_power = 9, .base_toughness = 12};
    counter_list_t pills;
    counter_inventory(&r, &pills);
    assert(!pills.used);
    assert(tracker_shift_stats(&r, 2, 2));
    assert(counter_available(&r, "+1/+1") == 2);
    assert(tracker_shift_stats(&r, 1, -1));
    counter_inventory(&r, &pills);
    assert(pills.used == 1 && !strcmp(pills.items[0].name, "+1/+1") && pills.items[0].amount == 1);
    assert(counter_take(&r, &pills) == COUNTER_OK);
    assert(!r.quantity && r.power_modifier == 2 && !r.toughness_modifier);
    assert(!counter_available(&r, "+1/+1"));
    assert(counter_give(&r, &pills) == COUNTER_OK);
    assert(r.power_modifier == 3 && r.toughness_modifier == 1);
    assert(r.base_power == 9 && r.base_toughness == 12);
    assert(tracker_shift_stats(&r, 0, -5));
    assert(!counter_available(&r, "+1/+1"));
    assert(tracker_shift_stats(&r, 0, 5));

    assert(tracker_confirm_name(&r, "Bird", TRACK_CREATURE));
    r.quantity = 5;
    assert(tracker_add_marker(&r, "Flying", MARK_ABILITY));
    counter_inventory(&r, &pills);
    assert(pills.used == 1 && pills.items[0].amount == 1);
    unchanged(&r, &pills, COUNTER_STACK, COUNTER_STACK);
}

static void quantities(void)
{
    tracker_record_t energy = {0}, treasure = {0}, other = {0};
    assert(tracker_confirm_name(&energy, "Energy", TRACK_NONCREATURE));
    assert(tracker_confirm_name(&treasure, "Treasure", TRACK_NONCREATURE));
    // A creature name is never a dedicated quantity, even if the vocabulary
    // also recognizes that spelling as a counter.
    assert(tracker_confirm_name(&other, "Feather", TRACK_CREATURE));
    other.quantity = treasure.quantity = 10;
    counter_list_t pills;
    counter_inventory(&other, &pills);
    assert(!pills.used);
    counter_inventory(&treasure, &pills);
    assert(!pills.used);
    counter_inventory(&energy, &pills);
    assert(!pills.used);
    energy.quantity = 4;
    counter_inventory(&energy, &pills);
    assert(pills.used == 1 && !strcmp(pills.items[0].name, "Energy") && pills.items[0].amount == 4);
    unchanged(&treasure, &pills, COUNTER_INVALID, COUNTER_INVALID);
    assert(counter_take(&energy, &pills) == COUNTER_OK && !energy.quantity);
    assert(counter_give(&energy, &pills) == COUNTER_OK && energy.quantity == 4);
    energy.quantity = INT32_MAX;
    assert(counter_give(&energy, &pills) == COUNTER_FULL && energy.quantity == INT32_MAX);
}

static void limits(void)
{
    tracker_record_t r = {.power_modifier = 1, .toughness_modifier = INT32_MAX};
    assert(tracker_add_marker(&r, "Flying", MARK_COUNTER));
    r.markers[0].amount = UINT16_MAX;
    assert(tracker_add_marker(&r, "Flying", MARK_ABILITY));
    assert(counter_available(&r, "Flying") == UINT16_MAX);
    counter_list_t list = {2, {{"Shield", 1}, {"Flying", 1}}};
    unchanged(&r, &list, COUNTER_INVALID, COUNTER_FULL);
    list = (counter_list_t){2, {{"+1/+1", 1}, {"Shield", 1}}};
    unchanged(&r, &list, COUNTER_INVALID, COUNTER_FULL);

    for (unsigned i = r.used; i < TRACKER_MARKERS; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "Custom %u", i);
        assert(tracker_add_marker(&r, name, MARK_COUNTER));
    }
    r.toughness_modifier = 1;
    unchanged(&r, &list, COUNTER_INVALID, COUNTER_FULL);
    list = (counter_list_t){1, {{"Custom 2", 3}}};
    assert(counter_give(&r, &list) == COUNTER_OK && r.markers[2].amount == 4);
    counter_inventory(&r, &list);
    assert(list.used == COUNTER_TYPES - 1);
    assert(counter_take(&r, &list) == COUNTER_OK && r.used == 1 && !r.power_modifier);
    assert(r.markers[0].kind == MARK_ABILITY);
    assert(counter_give(&r, &list) == COUNTER_OK);
    tracker_remove_marker(&r, 0);
    assert(tracker_add_marker(&r, "Last slot", MARK_COUNTER));
    counter_inventory(&r, &list);
    assert(list.used == COUNTER_TYPES);
}

static void invalid_selections(void)
{
    tracker_record_t r = {0};
    assert(tracker_add_marker(&r, "Flying", MARK_COUNTER));
    counter_list_t list = {2, {{"Flying", 1}, {"Flying", 1}}};
    unchanged(&r, &list, COUNTER_INVALID, COUNTER_INVALID);
    list.used = 0;
    unchanged(&r, &list, COUNTER_INVALID, COUNTER_INVALID);
    list.used = COUNTER_TYPES + 1;
    unchanged(&r, &list, COUNTER_INVALID, COUNTER_INVALID);
    list = (counter_list_t){1, {{"Flying", 0}}};
    unchanged(&r, &list, COUNTER_INVALID, COUNTER_INVALID);
    list = (counter_list_t){1, {{"+2/+2", 1}}};
    unchanged(&r, &list, COUNTER_INVALID, COUNTER_INVALID);
    memset(list.items[0].name, 'x', TRACKER_NAME_SIZE);
    unchanged(&r, &list, COUNTER_INVALID, COUNTER_INVALID);
}

int main(void)
{
    keywords();
    ability_copies();
    modifiers_and_stacks();
    quantities();
    limits();
    invalid_selections();
    puts("counter inventory: all tests passed");
}
