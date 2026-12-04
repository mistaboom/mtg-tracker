#include "group_sim.h"
#include "theme_catalog.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static sim_t air;
static sim_node_t *const nodes = air.node;

// Even the low 32 bits and the display names match.
static const uint64_t table = UINT64_C(0x105b82c5af3719d0);
static const uint64_t other = UINT64_C(0x721140d2af3719d0);

static tracker_group_t *g(unsigned i)
{
    assert(i < SIM_NODES && nodes[i].on);
    return &nodes[i].group;
}

static unsigned slot(uint16_t id)
{
    for (unsigned i = 0; i < PREF_COUNT; ++i)
        if (pref_at(i)->id == id) return i;
    assert(false);
    return 0;
}

static group_pref_t revision(unsigned i, uint16_t id)
{
    return g(i)->saved.prefs[slot(id)];
}

static void expect(unsigned i, uint64_t id, uint8_t theme, uint8_t brightness)
{
    assert(g(i)->saved.id == id && !g(i)->saved.joining);
    assert(group_value(g(i), PREF_THEME) == theme);
    assert(group_value(g(i), PREF_BRIGHTNESS) == brightness);
    assert(nodes[i].applied[slot(PREF_THEME)] == theme);
    assert(nodes[i].applied[slot(PREF_BRIGHTNESS)] == brightness);
}

static unsigned nearby(unsigned i, uint64_t id)
{
    unsigned matches = 0;
    for (unsigned k = 0; k < GROUP_NEARBY; ++k) {
        if (g(i)->nearby[k].id != id) continue;
        assert(strcmp(g(i)->nearby[k].name, "Table") == 0);
        ++matches;
    }
    return matches;
}

static void discover(unsigned i, uint64_t id)
{
    group_discover(g(i), true);
    sim_run(&air, 3000);
    assert(nearby(i, id) == 1);
}

static void join(unsigned i, uint64_t id)
{
    discover(i, id);
    assert(group_join(g(i), id));
    sim_run(&air, 3000);
    assert(g(i)->saved.id == id && !g(i)->saved.joining);
}

static void eight(void)
{
    sim_init(&air, 8);
    assert(GROUP_PEERS == 7);
    assert(group_create(g(0), table, "Table"));
    for (unsigned i = 1; i < 8; ++i) group_discover(g(i), true);
    sim_run(&air, 3000);
    for (unsigned i = 1; i < 8; ++i) assert(group_join(g(i), table));
    sim_run(&air, 3000);
    unsigned commits[8], applies[8], sends[8];
    for (unsigned i = 0; i < 8; ++i) {
        assert(group_peer_count(g(i)) == 7);
        commits[i] = nodes[i].commits;
        applies[i] = nodes[i].applies;
        sends[i] = nodes[i].sends;
    }

    // Passive reconciliation should consume bounded airtime and no flash.
    sim_run(&air, 60000);
    unsigned broadcasts = 0;
    for (unsigned i = 0; i < 8; ++i) {
        assert(nodes[i].commits == commits[i] && nodes[i].applies == applies[i]);
        unsigned count = nodes[i].sends - sends[i];
        assert(count && count <= 32);
        broadcasts += count;
    }
    printf("8 members, 7 peers each, %u broadcasts in 60 idle seconds, "
           "largest frame %zu B, store %zu B, host engine %zu B\n",
           broadcasts, air.largest_frame, nodes[0].len, sizeof(tracker_group_t));

    // A visitor cannot adopt a snapshot when all seven live slots are full.
    sim_boot(&nodes[8]);
    discover(8, table);
    assert(group_join(g(8), table));
    sim_run(&air, 12000);
    assert(!g(8)->saved.id && g(8)->saved.joining == table);
    for (unsigned i = 0; i < 8; ++i) assert(group_peer_count(g(i)) == 7);
    assert(group_forget(g(4)));
    sim_run(&air, 15000);
    assert(g(8)->saved.id == table);
    for (unsigned i = 0; i < SIM_NODES; ++i)
        if (i != 4) assert(group_peer_count(g(i)) == 7);
}

static void concurrent(void)
{
    sim_init(&air, 8);
    assert(group_create(g(0), table, "Table"));
    for (unsigned i = 1; i < 8; ++i) join(i, table);

    // Give each seat a turn as writer. Every seat observes the final edit.
    for (unsigned i = 0; i < 8; ++i) {
        assert(group_save(g(i), PREF_BRIGHTNESS, 20 + i));
        sim_run(&air, 3000);
    }
    for (unsigned i = 0; i < 8; ++i) {
        expect(i, table, MTG_THEME_DEFAULT, 27);
        // Seats 0 and 7 choose the same value. Seat 0 must still record
        // the winning revision or a delayed intermediate edit can undo it.
        assert(group_save(g(i), PREF_THEME, i ? i + 1 : 8));
        assert(revision(i, PREF_THEME).counter == revision(0, PREF_THEME).counter);
    }
    sim_tick(&air, 50);
    assert(air.pending == 8);
    // Highest writer first, then progressively older contenders, all twice.
    while (air.pending) {
        sim_frame_t frame = sim_take(&air, air.pending - 1);
        sim_deliver(&air, &frame);
        sim_deliver(&air, &frame);
    }
    for (unsigned i = 0; i < 8; ++i) {
        expect(i, table, 8, 27);
        assert(revision(i, PREF_THEME).writer == nodes[7].id);
        sim_boot(&nodes[i]);
        expect(i, table, 8, 27);
    }

    // Two disconnected halves update distinct fields. The only bridge is
    // between seats 3 and 4. The originators can go offline after one hop.
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned j = 4; j < 8; ++j) sim_connect(&air, i, j, false);
    assert(group_save(g(0), PREF_THEME, 19));
    assert(group_save(g(7), PREF_BRIGHTNESS, 56));
    sim_run(&air, 12000);
    expect(3, table, 19, 27);
    expect(4, table, 8, 56);
    sim_off(&nodes[0]);
    sim_off(&nodes[7]);
    sim_connect(&air, 3, 4, true);
    sim_run(&air, 15000);
    for (unsigned i = 1; i < 7; ++i) {
        expect(i, table, 19, 56);
        assert(revision(i, PREF_THEME).writer == nodes[0].id);
        assert(revision(i, PREF_BRIGHTNESS).writer == nodes[7].id);
    }
    sim_boot(&nodes[0]);
    sim_boot(&nodes[7]);
    sim_run(&air, 5000);
    expect(0, table, 19, 56);
    expect(7, table, 19, 56);
    uint64_t observed = revision(7, PREF_THEME).counter;
    sim_boot(&nodes[7]);
    assert(group_save(g(7), PREF_BRIGHTNESS, 34));
    assert(revision(7, PREF_BRIGHTNESS).counter > observed);
    sim_run(&air, 12000);
    for (unsigned i = 0; i < 8; ++i) expect(i, table, 19, 34);
}

static void late(void)
{
    sim_init(&air, 4);
    assert(group_save(g(0), PREF_THEME, 18));
    assert(group_save(g(0), PREF_BRIGHTNESS, 60));
    assert(group_create(g(0), table, "Table"));
    join(1, table);
    join(2, table);
    sim_off(&nodes[0]);
    sim_off(&nodes[2]);
    sim_boot(&nodes[1]);
    expect(1, table, 18, 60);
    assert(group_save(g(1), PREF_THEME, 36));

    // The visitor brings a higher clock from an unrelated group.
    assert(group_create(g(3), other, "Table"));
    for (unsigned v = 10; v < 40; ++v) assert(group_save(g(3), PREF_BRIGHTNESS, v));
    assert(group_forget(g(3)));
    discover(3, table);
    assert(group_join(g(3), table));
    assert(!group_save(g(3), PREF_BRIGHTNESS, 55));
    assert(!group_send(g(3), 1, NULL, 0));
    sim_tick(&air, 50);
    air.pending = 0; // Entire request lost before reboot.
    sim_boot(&nodes[3]);
    assert(!g(3)->saved.id && g(3)->saved.joining == table);

    // A failed adoption must leave publication disabled, even across boot.
    nodes[3].fail_store = true;
    sim_run(&air, 5000);
    assert(!g(3)->saved.id && g(3)->saved.joining == table);
    assert(!group_save(g(3), PREF_THEME, 21));
    expect(1, table, 36, 60);
    sim_boot(&nodes[3]);
    nodes[3].fail_store = false;
    sim_run(&air, 5000);
    expect(3, table, 36, 60);
    assert(revision(3, PREF_BRIGHTNESS).writer == nodes[0].id);
    assert(revision(3, PREF_THEME).writer == nodes[1].id);
    sim_off(&nodes[1]);
    sim_boot(&nodes[3]);
    assert(group_save(g(3), PREF_BRIGHTNESS, 81));
    sim_boot(&nodes[2]);
    expect(2, table, 18, 60);
    sim_run(&air, 6000);
    expect(2, table, 36, 81);
    sim_boot(&nodes[2]);
    expect(2, table, 36, 81);
}

static void isolation(void)
{
    sim_init(&air, 5);
    assert(group_create(g(0), table, "Table"));
    assert(group_create(g(1), other, "Table"));
    join(2, table);
    join(3, other);
    nodes[4].ms = UINT32_MAX - 26000; // Discovery expiry below spans clock wrap.
    discover(4, table);
    assert(nearby(4, other) == 1);
    assert(group_save(g(2), PREF_THEME, 11));
    assert(group_save(g(3), PREF_BRIGHTNESS, 47));
    sim_run(&air, 5000);
    expect(0, table, 11, 100);
    expect(1, other, MTG_THEME_DEFAULT, 47);
    assert(group_peer_count(g(0)) == 1 && group_peer_count(g(1)) == 1);

    uint8_t payload[] = {1, 0, 255};
    assert(group_send(g(2), 17, payload, sizeof(payload)));
    sim_flush(&air);
    assert(nodes[0].messages == 1 && nodes[0].sender == nodes[2].id);
    assert(nodes[0].topic == 17 && nodes[0].message_len == sizeof(payload));
    assert(memcmp(nodes[0].message, payload, sizeof(payload)) == 0);
    assert(!nodes[1].messages && !nodes[3].messages && !nodes[4].messages);
    uint8_t too_big[GROUP_FRAME_MAX] = {0};
    assert(!group_send(g(2), 17, too_big, sizeof(too_big)));

    // Hold an update in flight until after Forget. Local edits must stay
    // local across reboot. Explicitly joining the other table replaces them.
    assert(group_save(g(0), PREF_THEME, 22));
    sim_tick(&air, 50);
    assert(group_forget(g(2)));
    assert(!group_active(g(2)));
    sim_flush(&air);
    expect(2, 0, 11, 100);
    unsigned sends = nodes[2].sends;
    sim_boot(&nodes[2]);
    assert(group_save(g(2), PREF_THEME, 20));
    assert(!group_send(g(2), 17, payload, sizeof(payload)));
    sim_run(&air, 12000);
    assert(nodes[2].sends == sends && !group_active(g(2)));
    expect(2, 0, 20, 100);
    expect(0, table, 22, 100);
    assert(!group_peer_count(g(0)));
    join(2, other);
    expect(2, other, MTG_THEME_DEFAULT, 47);
    sim_off(&nodes[0]);
    sim_run(&air, 12000);
    assert(!nearby(4, table) && nearby(4, other) == 1);
}

static void local_font(void)
{
    sim_init(&air, 2);
    assert(group_value(g(0), PREF_FONT) == MTG_FONT_DEFAULT);
    assert(group_save(g(0), PREF_THEME, 18));
    assert(group_save(g(0), PREF_BRIGHTNESS, 71));
    assert(group_create(g(0), table, "Table"));

    // Reproduce a pre-font v1 record by removing just that stable-ID row.
    enum { COUNT = 28 + GROUP_NAME_MAX, RECORD = 19 };
    sim_node_t *n = &nodes[0];
    size_t pos = COUNT + 1;
    while (pos < n->len && (n->flash[pos] | n->flash[pos + 1] << 8) != PREF_FONT) pos += RECORD;
    assert(pos + RECORD <= n->len);
    n->flash[pos + 2] = UINT8_MAX; // A future local font also falls back safely.
    sim_boot(n);
    expect(0, table, 18, 71);
    assert(group_value(g(0), PREF_FONT) == MTG_FONT_DEFAULT);
    memmove(n->flash + pos, n->flash + pos + RECORD, n->len - pos - RECORD);
    n->len -= RECORD;
    --n->flash[COUNT];
    unsigned commits = n->commits;
    sim_boot(n);
    expect(0, table, 18, 71);
    assert(group_value(g(0), PREF_FONT) == MTG_FONT_DEFAULT && n->commits == commits);

    uint64_t clock = g(0)->saved.clock;
    for (unsigned id = 0; id < MTG_FONT_COUNT; ++id) {
        assert(group_save(g(0), PREF_FONT, id));
        assert(n->applied[slot(PREF_FONT)] == id && g(0)->saved.clock == clock);
        sim_boot(n);
        assert(group_value(g(0), PREF_FONT) == id);
    }
    assert(!group_save(g(0), PREF_FONT, MTG_FONT_COUNT));
    n->fail_store = true;
    assert(!group_save(g(0), PREF_FONT, MTG_FONT_DEFAULT));
    assert(n->applied[slot(PREF_FONT)] == MTG_FONT_COUNT - 1);
    n->fail_store = false;
    sim_boot(n);
    assert(group_value(g(0), PREF_FONT) == MTG_FONT_COUNT - 1);
    expect(0, table, 18, 71);

    discover(1, table);
    assert(group_join(g(1), table));
    assert(group_save(g(1), PREF_FONT, MTG_FONT_CRIMSON_PRO));
    sim_run(&air, 3000);
    expect(1, table, 18, 71);
    assert(group_value(g(1), PREF_FONT) == MTG_FONT_CRIMSON_PRO);
    assert(group_value(g(0), PREF_FONT) == MTG_FONT_COUNT - 1);
    assert(group_forget(g(1)));
    sim_boot(&nodes[1]);
    assert(group_value(g(1), PREF_FONT) == MTG_FONT_CRIMSON_PRO);
}

static void failures(void)
{
    sim_init(&air, 2);
    nodes[0].fail_store = true;
    assert(!group_create(g(0), table, "Table"));
    assert(!group_active(g(0)));
    nodes[0].fail_store = false;
    assert(group_create(g(0), table, "Table"));
    join(1, table);

    unsigned commits = nodes[0].commits, applies = nodes[0].applies;
    assert(!group_save(g(0), PREF_BRIGHTNESS, 9));
    assert(!group_save(g(0), PREF_THEME, MTG_THEME_INVALID));
    assert(!group_save(g(0), UINT16_MAX, 10));
    nodes[0].fail_store = true;
    assert(!group_save(g(0), PREF_THEME, 8));
    assert(!group_forget(g(0)));
    assert(nodes[0].commits == commits && nodes[0].applies == applies);
    sim_boot(&nodes[0]);
    expect(0, table, MTG_THEME_DEFAULT, 100);
    nodes[1].fail_send = true;
    assert(group_save(g(1), PREF_BRIGHTNESS, 42));
    sim_run(&air, 5000);
    expect(0, table, MTG_THEME_DEFAULT, 100);
    nodes[1].fail_send = false;
    sim_run(&air, 5000);
    expect(0, table, MTG_THEME_DEFAULT, 100);
    nodes[0].fail_store = false;
    sim_run(&air, 5000);
    expect(0, table, MTG_THEME_DEFAULT, 42);
    commits = nodes[0].commits;
    assert(group_save(g(0), PREF_BRIGHTNESS, 42));
    sim_run(&air, 5000);
    assert(nodes[0].commits == commits);
}

// Inspect the version 1 envelope independently of the production codec.
// The only snapshot payload beyond membership metadata is a set of shared
// preference records. A future ID can appear between any two known IDs.
static void wire(void)
{
    enum { COUNT = 28, FIRST = COUNT + 1, RECORD = 19 };
    sim_init(&air, 2);
    assert(group_create(g(0), table, "Table"));
    join(1, table);
    assert(group_save(g(0), PREF_THEME, 24));
    assert(group_save(g(0), PREF_BRIGHTNESS, 75));
    sim_tick(&air, 50);
    sim_frame_t f = sim_take(&air, 0);
    assert(f.source == nodes[0].id && !memcmp(f.bytes, "MG\1\1", 4));
    assert(f.len == (size_t)FIRST + f.bytes[COUNT] * RECORD);
    bool seen[PREF_COUNT] = {false};
    for (size_t i = FIRST; i < f.len; i += RECORD) {
        uint16_t id = f.bytes[i] | (uint16_t)f.bytes[i + 1] << 8;
        unsigned k = slot(id);
        assert(pref_at(k)->shared && !seen[k]);
        assert(f.bytes[i + 2] == group_value(g(0), id));
        seen[k] = true;
    }
    for (unsigned i = 0; i < PREF_COUNT; ++i) assert(seen[i] == pref_at(i)->shared);

    unsigned commits = nodes[1].commits;
    for (size_t n = 0; n < f.len; ++n) group_receive(g(1), f.source, f.bytes, n);
    group_receive(g(1), f.source, f.bytes, GROUP_FRAME_MAX + 1);
    group_receive(g(1), nodes[1].id, f.bytes, f.len);
    sim_frame_t bad = f;
    ++bad.bytes[2]; // Unsupported version.
    sim_deliver(&air, &bad);
    bad = f;
    bad.bytes[f.len - RECORD + 2] = 255; // Invalid final value after valid edits.
    sim_deliver(&air, &bad);
    bad = f;
    memcpy(bad.bytes + FIRST + RECORD, bad.bytes + FIRST, RECORD); // Duplicate ID.
    sim_deliver(&air, &bad);
    assert(nodes[1].commits == commits);
    expect(1, table, MTG_THEME_DEFAULT, 100);

    assert(f.len + RECORD <= sizeof(f.bytes));
    memmove(f.bytes + FIRST + 2 * RECORD, f.bytes + FIRST + RECORD,
            f.len - FIRST - RECORD);
    memset(f.bytes + FIRST + RECORD, 255, RECORD);
    ++f.bytes[COUNT];
    f.len += RECORD;
    sim_deliver(&air, &f);
    sim_deliver(&air, &f);
    expect(1, table, 24, 75);
    assert(nodes[1].commits == commits + 1);
    assert(g(1)->saved.clock == g(0)->saved.clock);
    sim_boot(&nodes[1]);
    expect(1, table, 24, 75);
}

static void cancel(void)
{
    sim_init(&air, 2);
    assert(group_create(g(0), table, "Table"));
    discover(1, table);
    assert(group_join(g(1), table));
    sim_tick(&air, 50);
    sim_frame_t request = sim_take(&air, 0);
    sim_deliver(&air, &request);
    assert(!group_peer_count(g(0))); // A request reserves space but is not membership.
    sim_frame_t stale = sim_take(&air, 0);
    // A well-framed reply can still omit a required preference. Replace
    // brightness with an unknown future ID, then also try omitting it.
    enum { COUNT = 44, RECORD = 19 };
    assert(stale.bytes[3] == 3 && stale.len == COUNT + 1u + stale.bytes[COUNT] * RECORD);
    sim_frame_t partial = stale;
    size_t pos = COUNT + 1;
    while (pos < partial.len &&
           (partial.bytes[pos] | (partial.bytes[pos + 1] << 8)) != PREF_BRIGHTNESS)
        pos += RECORD;
    assert(pos < partial.len);
    partial.bytes[pos] = partial.bytes[pos + 1] = 255;
    sim_deliver(&air, &partial);
    assert(!g(1)->saved.id && g(1)->saved.joining == table);
    memmove(partial.bytes + pos, partial.bytes + pos + RECORD, partial.len - pos - RECORD);
    --partial.bytes[COUNT];
    partial.len -= RECORD;
    sim_deliver(&air, &partial);
    assert(!g(1)->saved.id && g(1)->saved.joining == table);
    assert(group_forget(g(1)));
    sim_boot(&nodes[1]);
    assert(group_save(g(0), PREF_THEME, 7));
    discover(1, table);
    assert(group_join(g(1), table));
    sim_deliver(&air, &stale);
    assert(!g(1)->saved.id && g(1)->saved.joining == table);
    sim_run(&air, 5000);
    expect(1, table, 7, 100);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void (*run)(void); } cases[] = {
        {"eight", eight}, {"concurrent", concurrent}, {"late", late},
        {"isolation", isolation}, {"font", local_font}, {"failures", failures}, {"wire", wire}, {"cancel", cancel},
    };
    bool ran = false;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        if (argc > 2 || (argc == 2 && strcmp(argv[1], cases[i].name))) continue;
        cases[i].run();
        printf("%s passed\n", cases[i].name);
        ran = true;
    }
    if (!ran) {
        fprintf(stderr, "Usage: %s [eight|concurrent|late|isolation|font|failures|wire|cancel]\n", argv[0]);
        return 2;
    }
    return 0;
}
