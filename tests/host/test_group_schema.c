#include "group_sim.h"
#include <assert.h>

// Inspect actual v2 frames. A reply adds a destination and ticket.
enum { SNAPSHOT = 1, REPLY = 3, RECORD = 29 };

static uint8_t *record(sim_frame_t *f, uint16_t id)
{
    assert(f->bytes[2] == 2);
    assert(f->bytes[3] == SNAPSHOT || f->bytes[3] == REPLY);
    size_t count = f->bytes[3] == REPLY ? 44 : 28;
    assert(f->len == count + 1 + RECORD * f->bytes[count]);
    for (size_t pos = count + 1; pos < f->len; pos += RECORD) {
        uint8_t *p = f->bytes + pos;
        if ((p[0] | p[1] << 8) == id) return p;
    }
    return NULL;
}

static void relabel(uint8_t *p, uint16_t id)
{
    assert(p);
    p[0] = (uint8_t)id;
    p[1] = (uint8_t)(id >> 8);
}

int main(void)
{
    static sim_t air;
    sim_init(&air, 2);
    tracker_group_t *a = &air.node[0].group, *b = &air.node[1].group;
    assert(group_save(a, PREF_THEME, 3));
    assert(group_save(a, PREF_OPTIONAL, 61));
    assert(group_save(a, PREF_PRIVATE, 62));
    assert(group_save(b, PREF_OPTIONAL, 71));
    assert(group_save(b, PREF_PRIVATE, 72));
    assert(group_create(a, 42, "Table"));
    group_discover(b, true);
    sim_tick(&air, 50);
    sim_frame_t beacon = sim_take(&air, 0);
    assert(!record(&beacon, PREF_PRIVATE) && record(&beacon, PREF_FONT));
    sim_deliver(&air, &beacon);
    assert(group_join(b, 42));
    sim_tick(&air, 50);
    sim_frame_t request = sim_take(&air, 0);
    sim_deliver(&air, &request);
    sim_frame_t reply = sim_take(&air, 0);
    assert(!record(&reply, PREF_PRIVATE) && record(&reply, PREF_FONT));

    // Model another schema that lacks OPTIONAL and treats our PRIVATE ID
    // as shared. Its revision must never replace our local-only value.
    relabel(record(&reply, PREF_OPTIONAL), PREF_PRIVATE);
    sim_deliver(&air, &reply);
    assert(b->saved.id == 42);
    sim_boot(&air.node[1]);
    assert(group_value(b, PREF_THEME) == 3);
    assert(group_value(b, PREF_PRIVATE) == 72);
    assert(group_value(b, PREF_OPTIONAL) == pref_find(PREF_OPTIONAL)->default_value);
    sim_tick(&air, 50);
    sim_frame_t first = sim_take(&air, 0);
    uint8_t *optional = record(&first, PREF_OPTIONAL);
    assert(optional && !record(&first, PREF_PRIVATE));
    assert(optional[2] == pref_find(PREF_OPTIONAL)->default_value);
    for (unsigned j = 3; j < RECORD; ++j) assert(!optional[j]);
    sim_deliver(&air, &first);
    assert(group_value(a, PREF_OPTIONAL) == 61);

    // A private Save persists without advancing shared time or queuing a send.
    uint64_t clock = b->saved.clock;
    assert(group_save(b, PREF_PRIVATE, 73));
    sim_tick(&air, 50);
    assert(!air.pending && b->saved.clock == clock);
    assert(group_save(b, PREF_FONT, MTG_FONT_CRIMSON_PRO));
    assert(group_save(b, PREF_OPTIONAL, 81));
    sim_tick(&air, 50);
    sim_frame_t update = sim_take(&air, 0);
    assert(update.bytes[3] == SNAPSHOT && !record(&update, PREF_PRIVATE) && record(&update, PREF_FONT));
    sim_frame_t foreign = update;
    uint8_t *font = record(&foreign, PREF_OPTIONAL); // A duplicate shared ID rejects the packet.
    relabel(font, PREF_FONT);
    font[2] = MTG_FONT_MONOSPACE;
    sim_deliver(&air, &foreign);
    assert(group_value(a, PREF_FONT) == MTG_FONT_DEFAULT);
    foreign = update;
    relabel(record(&foreign, PREF_OPTIONAL), PREF_PRIVATE);
    sim_deliver(&air, &foreign);
    assert(group_value(a, PREF_PRIVATE) == 62);
    sim_deliver(&air, &update);
    sim_boot(&air.node[0]);
    sim_boot(&air.node[1]);
    assert(group_value(a, PREF_OPTIONAL) == 81);
    assert(group_value(a, PREF_FONT) == MTG_FONT_CRIMSON_PRO);
    assert(group_value(a, PREF_PRIVATE) == 62 && group_value(b, PREF_PRIVATE) == 73);
    return 0;
}
