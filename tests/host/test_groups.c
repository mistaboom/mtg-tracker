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

// Inspect the canonical wire bytes independently of the in-memory C layout.
enum { COUNT = 28, FIRST = COUNT + 1, RECORD = 29 };
static const uint64_t utc = UINT64_C(1800000000000);

static void same(group_pref_t a, group_pref_t b)
{
    assert(a.counter == b.counter && a.writer == b.writer && a.value == b.value);
    assert(a.human == b.human && a.order_ms == b.order_ms && a.edited_ms == b.edited_ms);
}

static sim_frame_t snapshot(unsigned i)
{
    unsigned before = air.pending;
    g(i)->due = true;
    group_tick(g(i), nodes[i].ms);
    assert(air.pending == before + 1);
    sim_frame_t f = sim_take(&air, before);
    assert(!memcmp(f.bytes, "MG\2\1", 4));
    assert(f.len == (size_t)FIRST + f.bytes[COUNT] * RECORD);
    return f;
}

static uint8_t *record(sim_frame_t *f, uint16_t id)
{
    for (unsigned pos = FIRST; pos < f->len; pos += RECORD)
        if ((f->bytes[pos] | f->bytes[pos + 1] << 8) == id) return f->bytes + pos;
    assert(false);
    return NULL;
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

static void seat_eight(void)
{
    sim_init(&air, 8);
    assert(GROUP_PEERS == 7);
    assert(group_create(g(0), table, "Table"));
    for (unsigned i = 1; i < 8; ++i) group_discover(g(i), true);
    sim_run(&air, 3000);
    for (unsigned i = 1; i < 8; ++i) assert(group_join(g(i), table));
    sim_run(&air, 3000);
}

static void eight(void)
{
    seat_eight();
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

// A and B lose contact with C through H. The only copy of A's old edit
// delivered across the partition comes from B, after B has restarted.
static void relay(void)
{
    seat_eight();
    for (unsigned i = 0; i < 8; ++i) nodes[i].edit_ms = utc;
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned j = 2; j < 8; ++j) sim_connect(&air, i, j, false);

    for (unsigned v = 40; v <= 55; ++v) assert(group_save(g(0), PREF_BRIGHTNESS, v));
    group_pref_t a = revision(0, PREF_BRIGHTNESS);
    assert(a.human && a.writer == nodes[0].id && a.edited_ms == utc);
    sim_frame_t original = snapshot(0);
    assert(original.recipients == 2);
    sim_deliver(&air, &original);
    same(revision(1, PREF_BRIGHTNESS), a);
    sim_off(&nodes[0]);
    sim_boot(&nodes[1]);
    same(revision(1, PREF_BRIGHTNESS), a);

    sim_run(&air, 15000);
    const group_edit_t isolated[] = {
        {PREF_BRIGHTNESS, 17}, {PREF_THEME, MTG_THEME_BLACKOUT_LOTUS},
        {PREF_FONT, MTG_FONT_CRIMSON_PRO}, {PREF_MOTION, 0}, {PREF_TIMEOUT, 10}, {PREF_RADIO, 0}
    };
    _Static_assert(sizeof(isolated) / sizeof(isolated[0]) == PREF_COUNT, "Exercise every preference");
    group_pref_t expected[PREF_COUNT];
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        unsigned author = i + 2;
        uint16_t id = isolated[i].id;
        assert(group_save(g(author), id, isolated[i].value));
        group_pref_t v = revision(author, id);
        assert(v.human && v.writer == nodes[author].id);
        expected[slot(id)] = v;
    }
    group_pref_t c = revision(2, PREF_BRIGHTNESS);
    assert(c.edited_ms == utc + 15000 && c.counter < a.counter);

    sim_tick(&air, 50);
    assert(air.pending >= 6);
    (void)sim_take(&air, 0); // Lose one edit's only immediate broadcast.
    while (air.pending) {
        sim_frame_t f = sim_take(&air, air.pending - 1);
        sim_deliver(&air, &f);
        sim_deliver(&air, &f);
    }
    sim_run(&air, 5000);
    for (unsigned i = 2; i < 8; ++i) same(revision(i, PREF_BRIGHTNESS), c);

    // Even after a clock correction on B, the forwarded bytes identify
    // A's original edit. Deliver it last to C and all of C's peers.
    nodes[1].edit_ms += 60000;
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned j = 2; j < 8; ++j) sim_connect(&air, i, j, true);
    sim_frame_t stale = snapshot(1);
    assert(stale.source == nodes[1].id && (stale.recipients & (1u << 2)));
    assert(!memcmp(record(&original, PREF_BRIGHTNESS), record(&stale, PREF_BRIGHTNESS), RECORD));
    sim_deliver(&air, &stale);
    same(revision(2, PREF_BRIGHTNESS), c);
    sim_boot(&nodes[0]);
    sim_run(&air, 6000);

    unsigned commits[8], applies[8];
    for (unsigned i = 0; i < 8; ++i) {
        sim_boot(&nodes[i]);
        commits[i] = nodes[i].commits;
        applies[i] = nodes[i].applies;
    }
    sim_run(&air, 60000);
    sim_deliver(&air, &stale);
    for (unsigned i = 0; i < 8; ++i) {
        assert(nodes[i].commits == commits[i] && nodes[i].applies == applies[i]);
        for (unsigned k = 0; k < PREF_COUNT; ++k) same(g(i)->saved.prefs[k], expected[k]);
    }
    printf("8/8 retained all six winners. C's later brightness won at counter %llu "
           "against A's %llu. Rebooted B relayed A byte-for-byte. No writes in 60 s of sync.\n",
           (unsigned long long)c.counter, (unsigned long long)a.counter);
}

static void ordering(void)
{
    sim_init(&air, 3);
    assert(group_create(g(0), table, "Table"));
    join(1, table);
    join(2, table);

    // Equal quantized times and counters use original writer, irrespective
    // of delivery order. Receiving the winner must survive clock rollback.
    for (unsigned i = 0; i < 3; ++i) {
        nodes[i].edit_ms = utc + i;
        assert(group_save(g(i), PREF_BRIGHTNESS, 40 + i));
        assert(revision(i, PREF_BRIGHTNESS).edited_ms == utc);
        assert(revision(i, PREF_BRIGHTNESS).counter == revision(0, PREF_BRIGHTNESS).counter);
    }
    sim_run(&air, 3000);
    group_pref_t first = revision(2, PREF_BRIGHTNESS);
    assert(first.writer == nodes[2].id && first.value == 42);
    for (unsigned i = 0; i < 3; ++i) same(revision(i, PREF_BRIGHTNESS), first);
    nodes[0].edit_ms = utc - 10000;
    assert(group_save(g(0), PREF_BRIGHTNESS, 51));
    group_pref_t backward = revision(0, PREF_BRIGHTNESS);
    assert(backward.edited_ms == utc - 10000 && backward.order_ms == first.order_ms);
    assert(backward.counter > first.counter);
    sim_run(&air, 3000);
    same(revision(1, PREF_BRIGHTNESS), backward);
    nodes[1].edit_ms = 0;
    sim_boot(&nodes[1]);
    assert(group_save(g(1), PREF_BRIGHTNESS, 52));
    group_pref_t reset = revision(1, PREF_BRIGHTNESS);
    assert(!reset.edited_ms && reset.order_ms == first.order_ms && reset.counter > backward.counter);
    nodes[1].edit_ms = utc + 12000;
    sim_run(&air, 3000);
    for (unsigned i = 0; i < 3; ++i) same(revision(i, PREF_BRIGHTNESS), reset);

    // Concurrent first edits from UTC, relative and absent clocks, in all
    // six delivery orders. The causal floor of brightness must not leak
    // into the independently edited theme.
    nodes[0].edit_ms = utc;
    nodes[1].edit_ms = UINT64_C(978307200000);
    nodes[2].edit_ms = 0;
    sim_frame_t edits[3];
    for (unsigned i = 0; i < 3; ++i) {
        assert(group_save(g(i), PREF_THEME, 5 + i));
        assert(revision(i, PREF_THEME).order_ms == nodes[i].edit_ms);
        edits[i] = snapshot(i);
    }
    group_pref_t winner = revision(0, PREF_THEME);
    sim_node_t *listener = &nodes[3];
    for (unsigned i = 0; i < 3; ++i) {
        for (unsigned j = 0; j < 3; ++j) {
            if (i == j) continue;
            listener->len = sim_legacy_member(listener->flash, table, nodes[1].id, -1);
            sim_boot(listener);
            unsigned order[] = {i, j, 3 - i - j};
            for (unsigned k = 0; k < 3; ++k) {
                sim_frame_t *f = &edits[order[k]];
                group_receive(g(3), f->source, f->bytes, f->len);
            }
            same(revision(3, PREF_THEME), winner);
        }
    }
}

static void invalid_time(void)
{
    sim_init(&air, 2);
    assert(group_create(g(0), table, "Table"));
    join(1, table);
    nodes[0].edit_ms = UINT64_MAX; // A broken clock cannot become a permanent winner.
    assert(group_save(g(0), PREF_THEME, 12));
    assert(revision(0, PREF_THEME).human && !revision(0, PREF_THEME).edited_ms);
    nodes[0].edit_ms = utc + 600000;
    nodes[1].edit_ms = utc;
    assert(group_save(g(0), PREF_BRIGHTNESS, 55));
    sim_frame_t f = snapshot(0);
    sim_deliver(&air, &f);
    assert(group_value(g(1), PREF_BRIGHTNESS) == 100);
    assert(!revision(1, PREF_BRIGHTNESS).order_ms);
    same(revision(1, PREF_THEME), revision(0, PREF_THEME)); // One future field cannot stall the table.
    // A later valid clock can accept the original edit without refreshing it.
    nodes[1].edit_ms = utc + 600000;
    sim_deliver(&air, &f);
    same(revision(1, PREF_BRIGHTNESS), revision(0, PREF_BRIGHTNESS));
    assert(revision(1, PREF_BRIGHTNESS).edited_ms == utc + 600000);

    // Both clocks step back. An already known causal floor can be inherited
    // by a new edit, but gives no license to accept a fresh future sample.
    nodes[1].edit_ms = utc;
    assert(group_save(g(0), PREF_BRIGHTNESS, 56));
    f = snapshot(0);
    sim_deliver(&air, &f);
    assert(group_value(g(1), PREF_BRIGHTNESS) == 55);
    nodes[0].edit_ms = utc;
    assert(group_save(g(0), PREF_BRIGHTNESS, 57));
    f = snapshot(0);
    sim_deliver(&air, &f);
    same(revision(1, PREF_BRIGHTNESS), revision(0, PREF_BRIGHTNESS));
    assert(revision(1, PREF_BRIGHTNESS).edited_ms == utc);
    assert(revision(1, PREF_BRIGHTNESS).order_ms == utc + 600000);
}

static void shortcuts(void)
{
    assert(pref_next_timeout(0) == 2 && pref_next_timeout(2) == 5);
    assert(pref_next_timeout(5) == 10 && pref_next_timeout(10) == 0);
    assert(pref_next_brightness(78, 78) == 10 && pref_next_brightness(10, 78) == 20);
    assert(pref_next_brightness(17, 78) == 20 && pref_next_brightness(20, 78) == 30);
    assert(pref_next_brightness(26, 78) == 30 && pref_next_brightness(30, 78) == 78);
    assert(pref_next_brightness(30, 17) == 100);
    assert(pref_next_theme(18, 18) == MTG_THEME_BLACKOUT_LOTUS);
    assert(pref_next_theme(MTG_THEME_BLACKOUT_LOTUS, 18) == 18);
    assert(pref_next_theme(MTG_THEME_BLACKOUT_LOTUS, MTG_THEME_INVALID) == MTG_THEME_DEFAULT);
}

static void batch(void)
{
    shortcuts();
    sim_init(&air, 2);
    nodes[0].edit_ms = nodes[1].edit_ms = utc;
    assert(group_save(g(0), PREF_BRIGHTNESS, 78));
    assert(group_save(g(0), PREF_THEME, 18));
    group_pref_t standalone = revision(0, PREF_THEME);
    assert(standalone.human && standalone.edited_ms == utc);
    assert(group_create(g(0), table, "Table"));
    same(revision(0, PREF_THEME), standalone);
    join(1, table);
    same(revision(1, PREF_THEME), standalone);
    group_pref_t radio = revision(0, PREF_RADIO);
    assert(!radio.human && !radio.counter && !radio.writer && !radio.edited_ms);

    // The form touched the two shortcuts, radio and timeout. A remote
    // Font arrives while it is open. Motion has returned to its saved value.
    group_edit_t edits[] = {{PREF_THEME, MTG_THEME_BLACKOUT_LOTUS}, {PREF_BRIGHTNESS, 17},
                            {PREF_TIMEOUT, 5}, {PREF_RADIO, 0}, {PREF_MOTION, 1}};
    const size_t count = sizeof(edits) / sizeof(edits[0]);
    assert(group_save(g(1), PREF_FONT, MTG_FONT_MONOSPACE));
    sim_run(&air, 3000);
    group_pref_t font = revision(1, PREF_FONT);
    group_pref_t motion = revision(0, PREF_MOTION);
    unsigned commits = nodes[0].commits, applies = nodes[0].applies;
    nodes[0].fail_store = true;
    assert(!group_save_edits(g(0), edits, count, true));
    assert(nodes[0].commits == commits && nodes[0].applies == applies);
    assert(!g(0)->saved.radio_local_off);
    same(revision(0, PREF_THEME), standalone);
    nodes[0].fail_store = false;
    edits[2].value = 3; // Reject invalid batches before applying any field.
    assert(!group_save_edits(g(0), edits, count, true));
    edits[2].value = 5;
    assert(group_save_edits(g(0), edits, count, true));
    assert(nodes[0].commits == commits + 1);
    assert(revision(0, PREF_THEME).counter == font.counter + 1);
    assert(revision(0, PREF_BRIGHTNESS).counter == font.counter + 2);
    assert(revision(0, PREF_TIMEOUT).counter == font.counter + 3);
    assert(revision(0, PREF_THEME).edited_ms == nodes[0].edit_ms);
    assert(revision(0, PREF_TIMEOUT).edited_ms == nodes[0].edit_ms);
    assert(group_save_edits(g(0), edits, count, true));
    assert(nodes[0].commits == commits + 1);
    sim_boot(&nodes[0]);
    assert(g(0)->saved.radio_local_off);
    assert(group_save(g(0), PREF_TIMEOUT, 2));
    assert(g(0)->saved.radio_local_off);
    sim_run(&air, 3000);
    for (unsigned i = 0; i < 2; ++i) {
        sim_boot(&nodes[i]);
        same(revision(i, PREF_FONT), font);
        same(revision(i, PREF_MOTION), motion);
        same(revision(i, PREF_RADIO), radio);
        expect(i, table, MTG_THEME_BLACKOUT_LOTUS, 17);
        assert(group_value(g(i), PREF_TIMEOUT) == 2);
        assert(g(i)->saved.restore_brightness == 78 && group_restore_theme(g(i)) == 18);
        assert(g(i)->saved.radio_local_off == (i == 0));
        assert(group_radio_enabled(g(i)) == (i != 0));
        assert(nodes[i].applied[slot(PREF_RADIO)] == (i != 0));
    }
    assert(group_save(g(0), PREF_RADIO, 1));
    assert(!g(0)->saved.radio_local_off);
    same(revision(0, PREF_RADIO), radio);

    // Shared shutdown remains pending, independently on each tracker.
    // Release is conditional on the same durable revision, even after reboot.
    assert(group_save(g(0), PREF_RADIO, 0));
    group_pref_t off = revision(0, PREF_RADIO);
    assert(off.human && off.writer == nodes[0].id);
    sim_frame_t delayed = snapshot(0);
    sim_deliver(&air, &delayed);
    sim_boot(&nodes[1]);
    same(revision(1, PREF_RADIO), off);
    assert(g(0)->saved.radio_pending && g(1)->saved.radio_pending);
    assert(group_radio_enabled(g(0)) && group_radio_enabled(g(1)));
    assert(nodes[0].applied[slot(PREF_RADIO)] && nodes[1].applied[slot(PREF_RADIO)]);
    nodes[1].fail_store = true;
    assert(!group_release_radio(g(1), &off) && g(1)->saved.radio_pending);
    nodes[1].fail_store = false;
    assert(group_release_radio(g(1), &off));
    sim_boot(&nodes[1]);
    sim_deliver(&air, &delayed);
    assert(!g(1)->saved.radio_pending && g(0)->saved.radio_pending);
    assert(group_radio_enabled(g(0)) && !group_radio_enabled(g(1)));
    assert(nodes[0].applied[slot(PREF_RADIO)] && !nodes[1].applied[slot(PREF_RADIO)]);
    same(revision(1, PREF_RADIO), off);
    assert(group_save(g(1), PREF_RADIO, 1));
    group_pref_t on = revision(1, PREF_RADIO);
    assert(on.human && on.counter > off.counter && on.writer == nodes[1].id);
    sim_run(&air, 3000);
    sim_deliver(&air, &delayed);
    for (unsigned i = 0; i < 2; ++i) {
        same(revision(i, PREF_RADIO), on);
        assert(!g(i)->saved.radio_pending && group_radio_enabled(g(i)));
    }
    assert(group_save(g(1), PREF_RADIO, 0));
    assert(!group_release_radio(g(1), &off) && g(1)->saved.radio_pending);

    // A local exception survives a full remote Off/On cycle. Clearing it
    // when the shared value is already On never creates a duplicate edit.
    group_edit_t local = {PREF_RADIO, 0};
    assert(group_save_edits(g(0), &local, 1, true));
    sim_run(&air, 3000);
    assert(group_save(g(1), PREF_RADIO, 1));
    sim_run(&air, 3000);
    sim_boot(&nodes[0]);
    same(revision(0, PREF_RADIO), revision(1, PREF_RADIO));
    assert(g(0)->saved.radio_local_off && !group_radio_enabled(g(0)));
    assert(group_save(g(0), PREF_RADIO, 1) && group_radio_enabled(g(0)));
    same(revision(0, PREF_RADIO), revision(1, PREF_RADIO));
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

static void themes(unsigned i, uint8_t current, uint8_t newest, uint8_t older, uint8_t restore)
{
    assert(group_value(g(i), PREF_THEME) == current);
    assert(g(i)->saved.prior_themes[0] == newest && g(i)->saved.prior_themes[1] == older);
    assert(group_restore_theme(g(i)) == restore);
}

static void theme_history(void)
{
    const uint8_t none = MTG_THEME_INVALID, black = MTG_THEME_BLACKOUT_LOTUS;
    sim_init(&air, 2);
    sim_node_t *n = &nodes[0];
    themes(0, MTG_THEME_DEFAULT, none, none, MTG_THEME_DEFAULT);
    assert(group_save(g(0), PREF_THEME, 18));
    assert(group_save(g(0), PREF_THEME, 7));
    assert(group_save(g(0), PREF_THEME, 21));
    themes(0, 21, 7, 18, 21);
    // Revisiting the newest prior must preserve the other distinct entry.
    assert(group_save(g(0), PREF_THEME, 7));
    themes(0, 7, 21, 18, 7);
    unsigned writes = n->commits;
    n->fail_store = true;
    assert(!group_save(g(0), PREF_THEME, black));
    themes(0, 7, 21, 18, 7);
    n->fail_store = false;
    sim_boot(n);
    themes(0, 7, 21, 18, 7);
    assert(group_save(g(0), PREF_THEME, black));
    assert(group_save(g(0), PREF_THEME, black));
    assert(n->commits == writes + 1);
    assert(group_checkpoint(g(0)));
    sim_boot(n);
    themes(0, black, 7, 21, 7);

    // Joining and later merges remember each device's own saved themes.
    assert(group_create(g(0), table, "Table"));
    assert(group_save(g(1), PREF_THEME, 12));
    join(1, table);
    sim_boot(&nodes[1]);
    themes(1, black, 12, MTG_THEME_DEFAULT, 12);
    sim_frame_t stale = snapshot(0);
    assert(group_save(g(0), PREF_THEME, 18));
    sim_frame_t incoming = snapshot(0);
    nodes[1].fail_store = true;
    sim_deliver(&air, &incoming);
    themes(1, black, 12, MTG_THEME_DEFAULT, 12);
    nodes[1].fail_store = false;
    sim_deliver(&air, &incoming);
    sim_deliver(&air, &incoming);
    sim_deliver(&air, &stale);
    same(revision(0, PREF_THEME), revision(1, PREF_THEME));
    sim_boot(&nodes[1]);
    themes(1, 18, black, 12, 18);
    themes(0, 18, black, 7, 18);
}

static void brightness_history(void)
{
    sim_init(&air, 1);
    sim_node_t *n = &nodes[0];
    assert(group_create(g(0), table, "Table"));
    assert(group_save(g(0), PREF_BRIGHTNESS, 65));
    // A saved level above the ceiling is itself the newest eligible value,
    // even if the local restore byte in the MS2 header is unusable.
    n->flash[44] = UINT8_MAX;
    sim_boot(n);
    assert(g(0)->saved.restore_brightness == 65);
    assert(group_save(g(0), PREF_BRIGHTNESS, 17));
    n->fail_store = true;
    assert(!group_save(g(0), PREF_BRIGHTNESS, 84));
    n->fail_store = false;
    assert(g(0)->saved.restore_brightness == 65);
    sim_boot(n);
    assert(g(0)->saved.restore_brightness == 65);

    // A raised Eco ceiling can disqualify the old restore level. Keep
    // membership and the actual saved brightness without writing on boot.
    unsigned writes = n->commits;
    n->flash[44] = DEVICE_ECO_MAX;
    sim_boot(n);
    assert(n->commits == writes && g(0)->saved.id == table);
    assert(group_value(g(0), PREF_BRIGHTNESS) == 17);
    assert(g(0)->saved.restore_brightness == DEVICE_BRIGHTNESS_MAX);
}

static void single_restore_ms2(void)
{
    const uint8_t none = MTG_THEME_INVALID, black = MTG_THEME_BLACKOUT_LOTUS;
    for (unsigned member = 0; member <= 1; ++member) {
        sim_init(&air, 1);
        sim_node_t *n = &nodes[0];
        assert(group_save(g(0), PREF_THEME, 18));
        if (member) {
            assert(group_create(g(0), table, "Table"));
            assert(group_save(g(0), PREF_THEME, black));
        }
        // Recreate the former 47-byte MS2 header with one ordinary restore
        // byte and optional delivery, keeping the same exact preference rows.
        assert(n->len == (member ? 281 : 223) && n->flash[3] == (2 | member));
        group_pref_t saved = revision(0, PREF_THEME);
        n->flash[3] = member;
        n->flash[45] = 18;
        memmove(n->flash + 47, n->flash + 48, n->len - 48);
        --n->len;
        unsigned writes = n->commits;
        sim_boot(n);
        assert(n->commits == writes && g(0)->saved.id == (member ? table : 0));
        same(revision(0, PREF_THEME), saved);
        themes(0, saved.value, member ? 18 : none, none, 18);
        assert(group_save(g(0), PREF_TIMEOUT, 2));
        assert(n->commits == writes + 1 && n->flash[3] == (2 | member));
        sim_boot(n);
        themes(0, saved.value, member ? 18 : none, none, 18);
        if (member) {
            // Missing or unusable local history never discards membership.
            n->flash[45] = black;
            n->flash[47] = 12;
            sim_boot(n);
            themes(0, black, 12, none, 12);
            n->flash[47] = none;
            sim_boot(n);
            themes(0, black, none, none, MTG_THEME_DEFAULT);
            assert(g(0)->saved.id == table);
        }
    }
}

static void migration(void)
{
    sim_init(&air, 2);
    sim_node_t *n = &nodes[0];
    // Pre-Font and unrecognized local Font both retain the rest of the group.
    for (int future = 0; future <= 1; ++future) {
        n->len = sim_legacy_member(n->flash, table, nodes[1].id, future ? UINT8_MAX : -1);
        sim_boot(n);
        expect(0, table, 18, 71);
        assert(group_value(g(0), PREF_FONT) == MTG_FONT_DEFAULT && !n->commits);
    }
    n->len = sim_legacy_member(n->flash, table, nodes[1].id, MTG_FONT_MONOSPACE);
    sim_boot(n);
    assert(group_value(g(0), PREF_FONT) == MTG_FONT_MONOSPACE);
    same(revision(0, PREF_FONT), (group_pref_t){.value = MTG_FONT_MONOSPACE});
    same(revision(0, PREF_THEME), (group_pref_t){.value = 18, .counter = 9, .writer = nodes[1].id});
    same(revision(0, PREF_BRIGHTNESS), (group_pref_t){.value = 71, .counter = 7, .writer = nodes[1].id});
    assert(g(0)->saved.clock == 14 && group_value(g(0), PREF_RADIO) == 1);
    assert(group_value(g(0), PREF_MOTION) == 1 && group_value(g(0), PREF_TIMEOUT) == 0);
    assert(group_restore_theme(g(0)) == 18 && g(0)->saved.restore_brightness == 71);

    // A correctly framed MG1 packet with a much larger legacy counter must
    // never strip v2 metadata or overwrite a known setting.
    sim_frame_t old = {.source = nodes[1].id, .recipients = 1, .len = FIRST + 2 * 19};
    memcpy(old.bytes, "MG\1\1", 4);
    memcpy(old.bytes + 4, n->flash + 4, 8);
    memcpy(old.bytes + 12, n->flash + 28, GROUP_NAME_MAX);
    old.bytes[COUNT] = 2;
    memcpy(old.bytes + FIRST, n->flash + 45, 2 * 19);
    old.bytes[FIRST + 2] = 42;
    old.bytes[FIRST + 3] = 253;
    sim_deliver(&air, &old);
    assert(!n->commits);
    n->edit_ms = utc;
    assert(group_save(g(0), PREF_BRIGHTNESS, 71));
    assert(!revision(0, PREF_BRIGHTNESS).human);
    assert(group_checkpoint(g(0)));
    assert(!memcmp(n->flash, "MS\2", 3));
    sim_boot(n);
    same(revision(0, PREF_BRIGHTNESS), (group_pref_t){.value = 71, .counter = 7, .writer = nodes[1].id});
    join(1, table);
    assert(group_value(g(1), PREF_FONT) == MTG_FONT_MONOSPACE);
    same(revision(1, PREF_THEME), revision(0, PREF_THEME));
    assert(group_save(g(0), PREF_BRIGHTNESS, 79));
    group_pref_t changed = revision(0, PREF_BRIGHTNESS);
    assert(changed.human && changed.counter > 14 && changed.writer == n->id);
    sim_deliver(&air, &old);
    same(revision(0, PREF_BRIGHTNESS), changed);
    sim_run(&air, 3000);
    same(revision(1, PREF_BRIGHTNESS), changed);

    // A legacy pending Join kept its ticket in clock and had no authored
    // rows. Reboot must continue that very admission rather than starting
    // a new group, losing the ticket, or publishing the visitor's values.
    sim_node_t *guest = &nodes[2];
    guest->len = sim_legacy_member(guest->flash, table, guest->id, MTG_FONT_DEFAULT);
    memcpy(guest->flash + 12, guest->flash + 4, 8);
    memset(guest->flash + 4, 0, 8);
    memset(guest->flash + 48, 0, 16);
    memset(guest->flash + 67, 0, 16);
    sim_boot(guest);
    assert(g(2)->saved.joining == table && g(2)->saved.clock == 14 && !guest->commits);
    sim_run(&air, 3000);
    expect(2, table, 18, 79);
    same(revision(2, PREF_BRIGHTNESS), changed);
    assert(group_value(g(2), PREF_FONT) == MTG_FONT_MONOSPACE);
}

static void shared_font(void)
{
    sim_init(&air, 2);
    sim_node_t *n = &nodes[0];
    assert(group_save(g(0), PREF_THEME, 18));
    assert(group_save(g(0), PREF_BRIGHTNESS, 71));
    assert(group_create(g(0), table, "Table"));
    join(1, table);
    for (unsigned id = 0; id < MTG_FONT_COUNT; ++id) {
        assert(group_save(g(0), PREF_FONT, id));
        assert(n->applied[slot(PREF_FONT)] == id);
        sim_boot(n);
        sim_run(&air, 3000);
        assert(group_value(g(0), PREF_FONT) == id && group_value(g(1), PREF_FONT) == id);
        assert(nodes[1].applied[slot(PREF_FONT)] == id);
        same(revision(1, PREF_FONT), revision(0, PREF_FONT));
    }
    assert(!group_save(g(0), PREF_FONT, MTG_FONT_COUNT));
    n->fail_store = true;
    assert(!group_save(g(0), PREF_FONT, MTG_FONT_DEFAULT));
    assert(n->applied[slot(PREF_FONT)] == MTG_FONT_COUNT - 1);
    n->fail_store = false;
    sim_boot(n);
    assert(group_value(g(0), PREF_FONT) == MTG_FONT_COUNT - 1);
    expect(0, table, 18, 71);

    assert(group_save(g(1), PREF_FONT, MTG_FONT_CRIMSON_PRO));
    sim_run(&air, 3000);
    group_pref_t chosen = revision(1, PREF_FONT);
    same(revision(0, PREF_FONT), chosen);
    assert(group_forget(g(1)));
    sim_boot(&nodes[1]);
    assert(group_create(g(1), other, "Table"));
    same(revision(1, PREF_FONT), chosen);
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

// Inspect the version 2 envelope independently of the production codec.
// The only snapshot payload beyond membership metadata is a set of shared
// preference records. A future ID can appear between any two known IDs.
static void wire(void)
{
    sim_init(&air, 2);
    assert(group_create(g(0), table, "Table"));
    join(1, table);
    assert(group_save(g(0), PREF_THEME, 24));
    assert(group_save(g(0), PREF_BRIGHTNESS, 75));
    sim_tick(&air, 50);
    sim_frame_t f = sim_take(&air, 0);
    assert(f.source == nodes[0].id && !memcmp(f.bytes, "MG\2\1", 4));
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
    // Invalid author, exhausted counter, reserved actual-time code, order
    // outside the supported century, or actual time above the causal floor.
    bad = f;
    memset(record(&bad, PREF_THEME) + 11, 0, 8);
    sim_deliver(&air, &bad);
    bad = f;
    memset(record(&bad, PREF_THEME) + 3, 255, 8);
    sim_deliver(&air, &bad);
    bad = f;
    record(&bad, PREF_THEME)[24] = 1;
    sim_deliver(&air, &bad);
    bad = f;
    memset(record(&bad, PREF_THEME) + 19, 255, 5);
    sim_deliver(&air, &bad);
    bad = f;
    record(&bad, PREF_THEME)[24] = 2;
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
    enum { COUNT = 44 };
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
        {"eight", eight}, {"relay", relay}, {"ordering", ordering}, {"time", invalid_time}, {"batch", batch},
        {"concurrent", concurrent}, {"late", late}, {"themes", theme_history}, {"brightness", brightness_history},
        {"ms2", single_restore_ms2},
        {"isolation", isolation}, {"font", shared_font}, {"migration", migration}, {"failures", failures}, {"wire", wire}, {"cancel", cancel},
    };
    bool ran = false;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        if (argc > 2 || (argc == 2 && strcmp(argv[1], cases[i].name))) continue;
        cases[i].run();
        printf("%s passed\n", cases[i].name);
        ran = true;
    }
    if (!ran) {
        fprintf(stderr, "Usage: %s [eight|relay|ordering|time|batch|concurrent|late|themes|brightness|ms2|isolation|font|migration|failures|wire|cancel]\n", argv[0]);
        return 2;
    }
    return 0;
}
