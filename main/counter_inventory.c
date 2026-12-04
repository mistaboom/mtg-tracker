#include "counter_inventory.h"
#include "keyboard.h"
#include <string.h>

static const char paired[] = "+1/+1";

static unsigned counter_flags(const vocabulary_t *entry)
{
    return entry->actions & (VOC_COUNTER | VOC_CREATURE_COUNTER);
}

// Use the full catalog. Picker projections hide some counters (e.g. Energy).
static bool capable(const char *name)
{
    keyboard_pool_t pool = {vocabulary, vocabulary_count, counter_flags, 0};
    return keyboard_actions_for_name(pool, name) != 0;
}

static bool dedicated(const tracker_record_t *r, const char *name)
{
    return r->mode == TRACK_NONCREATURE && !strcmp(r->name, name) &&
           !tracker_is_stat_modifier(name) && capable(name);
}

uint32_t counter_available(const tracker_record_t *r, const char *name)
{
    if (!r || !tracker_valid(r) || !tracker_valid_name(name)) return 0;
    if (!tracker_has_creature_sections(r)) return dedicated(r, name) ? r->quantity : 0;
    if (!strcmp(name, paired)) {
        int32_t p = r->power_modifier, t = r->toughness_modifier;
        if (p <= 0 || t <= 0) return 0;
        return p < t ? p : t;
    }

    bool keyword = capable(name);
    uint32_t count = 0;
    for (unsigned i = 0; i < r->used; ++i) {
        const tracker_marker_t *m = &r->markers[i];
        if (strcmp(m->name, name)) continue;
        // A number printed on an ability is a parameter, never a copy count.
        if (m->kind == MARK_COUNTER || keyword)
            count += m->kind == MARK_NUMBERED_ABILITY ? 1 : m->amount;
    }
    return count;
}

static bool contains(const counter_list_t *list, unsigned end, const char *name)
{
    for (unsigned i = 0; i < end; ++i)
        if (!strcmp(list->items[i].name, name)) return true;
    return false;
}

static void include(const tracker_record_t *r, counter_list_t *out, const char *name)
{
    if (contains(out, out->used, name)) return;
    uint32_t count = counter_available(r, name);
    if (!count) return;
    counter_item_t *item = &out->items[out->used++];
    strcpy(item->name, name);
    item->amount = count;
}

void counter_inventory(const tracker_record_t *r, counter_list_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!r || !tracker_valid(r)) return;
    if (!tracker_has_creature_sections(r)) {
        include(r, out, r->name);
        return;
    }
    include(r, out, paired);
    for (unsigned i = 0; i < r->used; ++i) include(r, out, r->markers[i].name);
}

bool counter_selection_valid(const counter_list_t *list)
{
    if (!list || !list->used || list->used > COUNTER_TYPES) return false;
    for (unsigned i = 0; i < list->used; ++i) {
        const counter_item_t *item = &list->items[i];
        if (!item->amount || item->amount > INT32_MAX || !tracker_valid_name(item->name) ||
            (tracker_is_stat_modifier(item->name) && strcmp(item->name, paired)) ||
            contains(list, i, item->name)) return false;
    }
    return true;
}

static counter_result_t check(const tracker_record_t *r, const counter_list_t *list)
{
    if (!r || !tracker_valid(r) || !counter_selection_valid(list)) return COUNTER_INVALID;
    if (tracker_has_creature_sections(r) && r->quantity > 1) return COUNTER_STACK;
    return COUNTER_OK;
}

static void remove_copies(tracker_record_t *r, const char *name, uint32_t left)
{
    // Preflight guarantees any copies beyond explicit counters are eligible
    // abilities. Removing a slot shifts its successor into the same index.
    for (unsigned pass = 0; pass < 2 && left; ++pass) {
        for (unsigned i = 0; i < r->used && left;) {
            tracker_marker_t *m = &r->markers[i];
            bool explicit_counter = m->kind == MARK_COUNTER;
            if (explicit_counter != (pass == 0) || strcmp(m->name, name)) {
                ++i;
                continue;
            }
            uint32_t copies = m->kind == MARK_NUMBERED_ABILITY ? 1 : m->amount;
            if (left < copies) {
                m->amount -= left;
                return;
            }
            left -= copies;
            tracker_remove_marker(r, i);
        }
    }
}

counter_result_t counter_take(tracker_record_t *r, const counter_list_t *list)
{
    counter_result_t result = check(r, list);
    if (result != COUNTER_OK) return result;
    for (unsigned i = 0; i < list->used; ++i) {
        const counter_item_t *item = &list->items[i];
        if (item->amount > counter_available(r, item->name)) return COUNTER_INVALID;
    }
    for (unsigned i = 0; i < list->used; ++i) {
        const counter_item_t *item = &list->items[i];
        int32_t n = (int32_t)item->amount;
        if (r->mode == TRACK_NONCREATURE) r->quantity -= n;
        else if (!strcmp(item->name, paired)) tracker_shift_stats(r, -n, -n);
        else remove_copies(r, item->name, item->amount);
    }
    return COUNTER_OK;
}

counter_result_t counter_give(tracker_record_t *r, const counter_list_t *list)
{
    counter_result_t result = check(r, list);
    if (result != COUNTER_OK) return result;
    if (r->mode == TRACK_NONCREATURE) {
        const counter_item_t *item = &list->items[0];
        if (list->used != 1 || !dedicated(r, item->name)) return COUNTER_INVALID;
        if ((int64_t)r->quantity + item->amount > INT32_MAX) return COUNTER_FULL;
        r->quantity += (int32_t)item->amount;
        return COUNTER_OK;
    }

    // Distinct keys let us check the entire batch without a second tracker
    // record on the board's task stack. New keywords always need counter slots,
    // even if the destination already has a matching printed ability.
    unsigned slots = r->used;
    for (unsigned i = 0; i < list->used; ++i) {
        const counter_item_t *item = &list->items[i];
        if (!strcmp(item->name, paired)) {
            if ((int64_t)r->power_modifier + item->amount > INT32_MAX ||
                (int64_t)r->toughness_modifier + item->amount > INT32_MAX) return COUNTER_FULL;
            continue;
        }
        int index = tracker_find_marker(r, item->name, MARK_COUNTER);
        unsigned held = index < 0 ? 0 : r->markers[index].amount;
        if (item->amount > UINT16_MAX - held) return COUNTER_FULL;
        if (index < 0 && ++slots > TRACKER_MARKERS) return COUNTER_FULL;
    }
    for (unsigned i = 0; i < list->used; ++i) {
        const counter_item_t *item = &list->items[i];
        int32_t n = (int32_t)item->amount;
        if (!strcmp(item->name, paired)) tracker_shift_stats(r, n, n);
        else tracker_add_counters(r, item->name, (uint16_t)n);
    }
    return COUNTER_OK;
}
