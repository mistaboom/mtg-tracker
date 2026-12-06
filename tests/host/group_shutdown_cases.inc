// Run with flash copied immediately after the production eight-seat pairing
// scenario. Keep the real authenticated envelopes, store, merger and retries.
// This air filter models the physical stop, interlocks and packet loss.
#include "group_shutdown_internal.h"

static struct { uint8_t bytes[WIFI_STORE_MAX]; size_t len; } paired[8];
static unsigned occupied, lose_ack, lose_receipt;
static bool snapshot_only;
static sim_frame_t offer, ack, receipt;

static void capture_pairing(void)
{
    for (unsigned i = 0; i < 8; ++i) {
        assert(nodes[i].len == 545 && nodes[i].len <= WIFI_STORE_MAX);
        paired[i].len = nodes[i].len;
        memcpy(paired[i].bytes, nodes[i].flash, nodes[i].len);
    }
}

static void reset_delivery(void)
{
    sim_init(&air, 8);
    occupied = lose_ack = lose_receipt = 0;
    snapshot_only = false;
    offer = ack = receipt = (sim_frame_t){0};
    for (unsigned i = 0; i < 8; ++i) {
        nodes[i].restore = restore;
        nodes[i].len = paired[i].len;
        memcpy(nodes[i].flash, paired[i].bytes, paired[i].len);
        sim_boot(&nodes[i]);
        nodes[i].edit_ms = PREF_TIME_UTC + 10000;
        assert(group_radio_enabled(&nodes[i].group));
    }
}

static void delivery_run(unsigned ms)
{
    while (ms) {
        unsigned dt = ms > 50 ? 50 : ms;
        ms -= dt;
        for (unsigned i = 0; i < 8; ++i) {
            sim_node_t *n = &nodes[i];
            if (!n->on || !group_radio_enabled(&n->group)) continue;
            n->ms += dt;
            n->edit_ms += dt;
            group_tick(&n->group, n->ms);
            group_shutdown_tick(&n->group, n->ms, occupied & (1u << i));
        }
        while (air.pending) {
            sim_frame_t f = sim_take(&air, 0);
            if (f.bytes[1] == 'G') {
                unsigned kind = f.bytes[3];
                if (kind == SHUTDOWN_OFFER) offer = f;
                if (kind == SHUTDOWN_SAVED) {
                    ack = f;
                    if (lose_ack & (1u << (f.source - nodes[0].id))) continue;
                }
                if (kind == SHUTDOWN_RECEIPT) {
                    receipt = f;
                    f.recipients &= ~lose_receipt;
                }
                if (snapshot_only && kind != 1) continue;
                // Lose ordinary snapshots in the other direction of this
                // test. The complete batch still travels with each offer.
                if (!snapshot_only && kind == 1) continue;
            }
            for (unsigned i = 0; i < 8; ++i)
                if (!group_radio_enabled(&nodes[i].group)) f.recipients &= ~(1u << i);
            sim_deliver(&air, &f);
        }
    }
}

static void exact_radio(unsigned i, group_pref_t v)
{
    const group_pref_t *w = group_revision(&nodes[i].group, PREF_RADIO);
    assert(w->value == v.value && w->human == v.human && w->writer == v.writer &&
           w->counter == v.counter && w->edited_ms == v.edited_ms && w->order_ms == v.order_ms);
}

static group_pref_t share_off(void)
{
    const group_edit_t batch[] = {{PREF_MOTION, 0}, {PREF_BRIGHTNESS, 17}, {PREF_RADIO, 0}};
    assert(group_save_edits(&nodes[0].group, batch, 3, false));
    group_shutdown_status_t d = group_shutdown_status(&nodes[0].group);
    assert(d.state == GROUP_SHUTDOWN_SENDING && d.known == 7 && !d.confirmed);
    return *group_revision(&nodes[0].group, PREF_RADIO);
}

static void confirmed_shutdown(void)
{
    reset_delivery();
    tracker_group_t *a = &nodes[0].group;
    // Snapshots are dropped. Only the shutdown offer can deliver Blackout.
    assert(group_save(a, PREF_THEME, MTG_THEME_BLACKOUT_LOTUS));
    assert(wifi_enable(&syncs[6], false));
    group_pref_t off = share_off();
    occupied = 1;
    delivery_run(13000);
    assert(group_radio_enabled(a) && !offer.len); // Local interlock pauses attempts.
    occupied = 1u << 1;
    lose_ack = 1u << 2;
    nodes[3].fail_store = true;
    delivery_run(1800);
    group_shutdown_status_t d = group_shutdown_status(a);
    assert(d.known == 7 && d.confirmed == 4 && d.busy == 1);
    for (unsigned i = 1; i < 4; ++i) assert(group_radio_enabled(&nodes[i].group));
    assert(group_value(&nodes[3].group, PREF_RADIO)); // No ACK on a failed atomic write.
    sim_boot(&nodes[0]);
    sim_boot(&nodes[2]); // Saved but ACK lost. Retry survives both restarts.
    assert(group_shutdown_status(a).confirmed == 4);
    nodes[3].fail_store = false;
    lose_ack = occupied = 0;
    delivery_run(6000);
    d = group_shutdown_status(a);
    assert(d.state == GROUP_SHUTDOWN_DONE && d.known == 7 && d.confirmed == 7 && !d.busy);
    assert(offer.len == 203 && ack.len == 57 && receipt.len == 113);
    for (unsigned i = 0; i < 8; ++i) {
        sim_boot(&nodes[i]);
        tracker_group_t *g = &nodes[i].group;
        assert(!group_radio_enabled(g) && g->saved.id == table);
        assert(group_value(g, PREF_BRIGHTNESS) == 17 && !group_value(g, PREF_MOTION));
        assert(group_value(g, PREF_THEME) == MTG_THEME_BLACKOUT_LOTUS);
        assert(g->saved.prior_themes[0] == MTG_THEME_DEFAULT && g->saved.prior_themes[1] == MTG_THEME_INVALID);
        exact_radio(i, off);
        assert(wifi_selected(&syncs[i]) && syncs[i].saved.disabled == (i == 6));
        assert(group_save(g, PREF_RADIO, 1)); // Human reversal on each stopped tracker.
        group_pref_t on = *group_revision(g, PREF_RADIO);
        assert(on.counter > off.counter && on.writer == g->device);
        group_receive(g, offer.source, offer.bytes, offer.len);
        group_receive(g, receipt.source, receipt.bytes, receipt.len);
        exact_radio(i, on);
        assert(group_radio_enabled(g));
        nodes[i].service = service;
        nodes[i].hear = hear;
    }
    // Exercise the actual channel planner and ordinary reunion. No Join,
    // profile edit or check request. Restore the fixture's original router.
    ap[0].channel = 11;
    password[0] = first;
    assert(group_save(a, PREF_TIMEOUT, 5));
    run(300000);
    for (unsigned i = 0; i < 8; ++i) {
        tracker_group_t *g = &nodes[i].group;
        assert(g->saved.id == table && group_radio_enabled(g) && group_value(g, PREF_TIMEOUT) == 5);
        assert(station[i] == (i == 6 ? NET_OFF : NET_ONLINE));
        exact_radio(i, *group_revision(a, PREF_RADIO));
    }
}

static void incomplete_shutdown(void)
{
    reset_delivery();
    tracker_group_t *a = &nodes[0].group, *b = &nodes[1].group;
    sim_off(&nodes[7]);
    sim_boot(&nodes[0]); // Absent seat survives even loss of the live roster.
    group_pref_t off = share_off();
    lose_receipt = 1u << 1;
    lose_ack = 1u << 2;
    delivery_run(26000);
    group_shutdown_status_t d = group_shutdown_status(a);
    assert(d.state == GROUP_SHUTDOWN_PARTIAL && d.known == 7 && d.confirmed == 5);
    assert(group_radio_enabled(a) && group_radio_enabled(b) && group_radio_enabled(&nodes[2].group));
    assert(group_shutdown_status(b).state == GROUP_SHUTDOWN_PARTIAL);
    assert(group_shutdown_status(&nodes[2].group).state == GROUP_SHUTDOWN_PARTIAL);
    sim_boot(&nodes[0]);
    unsigned sent = nodes[0].sends;
    delivery_run(30000); // Decide later leaves no periodic shutdown campaign.
    assert(nodes[0].sends - sent < 17 && group_shutdown_status(a).state == GROUP_SHUTDOWN_PARTIAL);
    assert(group_shutdown_retry(a));
    sim_boot(&nodes[7]);
    lose_receipt = lose_ack = 0;
    delivery_run(7000);
    assert(group_shutdown_status(a).confirmed == 7);
    for (unsigned i = 0; i < 8; ++i) {
        assert(!group_radio_enabled(&nodes[i].group));
        exact_radio(i, off);
    }

    reset_delivery();
    sim_off(&nodes[7]);
    off = share_off();
    delivery_run(14000);
    assert(group_shutdown_finish(a));
    sim_boot(&nodes[0]);
    occupied = 1;
    delivery_run(5000);
    assert(group_radio_enabled(a));
    occupied = 0;
    delivery_run(500);
    assert(!group_radio_enabled(a) && group_shutdown_status(a).confirmed == 6);
    exact_radio(0, off);
    sim_boot(&nodes[7]);
    assert(group_value(&nodes[7].group, PREF_RADIO)); // Never claimed delivery to this seat.
}

static void shutdown_authentication(void)
{
    reset_delivery();
    tracker_group_t *a = &nodes[0].group, *b = &nodes[1].group;
    snapshot_only = true;
    group_pref_t off = share_off();
    delivery_run(13000);
    assert(offer.len && !ack.len && !receipt.len);
    assert(group_shutdown_status(a).state == GROUP_SHUTDOWN_PARTIAL);
    assert(group_shutdown_status(b).state == GROUP_SHUTDOWN_PARTIAL && group_radio_enabled(b));
    exact_radio(1, off);
    // No ordinary snapshot authorizes shutdown. A real offer also needs
    // its original relay, body, group and tag. One flipped byte fails closed.
    group_receive(b, nodes[2].id, offer.bytes, offer.len);
    group_receive(b, offer.source, offer.bytes, offer.len - GROUP_TAG_SIZE);
    for (unsigned i = 0; i < offer.len; ++i) {
        offer.bytes[i] ^= 1;
        group_receive(b, offer.source, offer.bytes, offer.len);
        offer.bytes[i] ^= 1;
    }
    assert(!b->saved.delivery.armed && group_radio_enabled(b));
    group_receive(b, offer.source, offer.bytes, offer.len);
    group_shutdown_tick(b, nodes[1].ms, false);
    assert(air.pending == 1);
    sim_frame_t saved = sim_take(&air, 0);
    assert(saved.bytes[3] == SHUTDOWN_SAVED);
    group_receive(a, nodes[2].id, saved.bytes, saved.len);
    saved.bytes[20] ^= 1;
    group_receive(a, saved.source, saved.bytes, saved.len);
    saved.bytes[20] ^= 1;
    assert(!group_shutdown_status(a).confirmed);
    nodes[0].fail_store = true;
    group_receive(a, saved.source, saved.bytes, saved.len);
    assert(!group_shutdown_status(a).confirmed && !air.pending);
    nodes[0].fail_store = false;
    group_receive(a, saved.source, saved.bytes, saved.len);
    group_receive(a, saved.source, saved.bytes, saved.len);
    assert(group_shutdown_status(a).confirmed == 1 && air.pending == 2);
    sim_frame_t proof = sim_take(&air, 0);
    assert(proof.bytes[3] == SHUTDOWN_RECEIPT);
    group_receive(b, nodes[2].id, proof.bytes, proof.len);
    group_shutdown_tick(b, nodes[1].ms, false);
    assert(group_radio_enabled(b));
    // A late authentic receipt and a repeated offer cannot override an
    // explicit local deferral, even after a reboot. Retry keeps the edit.
    group_shutdown_tick(b, nodes[1].ms + 14000, false);
    nodes[1].fail_store = true;
    assert(!group_shutdown_later(b));
    nodes[1].fail_store = false;
    assert(group_shutdown_later(b));
    sim_boot(&nodes[1]);
    group_receive(b, offer.source, offer.bytes, offer.len);
    group_receive(b, proof.source, proof.bytes, proof.len);
    group_shutdown_tick(b, 100, false);
    assert(group_radio_enabled(b) && b->saved.delivery.deferred);
    assert(group_shutdown_status(b).state == GROUP_SHUTDOWN_PARTIAL);
    sim_boot(&nodes[1]);
    exact_radio(1, off);
    assert(group_shutdown_retry(b));
    group_receive(b, proof.source, proof.bytes, proof.len);
    sim_boot(&nodes[1]);
    group_shutdown_tick(b, 100, true); // New critical work arrived after the ACK.
    assert(group_radio_enabled(b));
    group_shutdown_tick(b, 200, false);
    assert(!group_radio_enabled(b));
    assert(group_save(b, PREF_RADIO, 1));
    // A fresh local On supersedes the earlier complete offer and release.
    group_receive(b, offer.source, offer.bytes, offer.len);
    group_receive(b, proof.source, proof.bytes, proof.len);
    assert(group_radio_enabled(b) && group_value(b, PREF_RADIO));
    // An orphaned receipt/snapshot can be resolved by explicit local choice.
    assert(group_shutdown_finish(&nodes[3].group));
    group_shutdown_tick(&nodes[3].group, nodes[3].ms, false);
    assert(!group_radio_enabled(&nodes[3].group));
    exact_radio(3, off);

    // An explicit Forget during a received hold discards this group's
    // authority. Neither reboot nor replay can turn that into a local Off.
    tracker_group_t *orphan = &nodes[4].group;
    assert(group_forget(orphan));
    sim_boot(&nodes[4]);
    group_receive(orphan, offer.source, offer.bytes, offer.len);
    group_shutdown_tick(orphan, 60000, false);
    assert(group_radio_enabled(orphan));
    assert(group_shutdown_status(orphan).state == GROUP_SHUTDOWN_PARTIAL);
    assert(group_shutdown_later(orphan));
    sim_boot(&nodes[4]);
    assert(orphan->saved.delivery.deferred && group_radio_enabled(orphan));
    assert(group_shutdown_finish(orphan));
    sim_boot(&nodes[4]);
    group_shutdown_tick(orphan, 0, false);
    assert(!group_radio_enabled(orphan));
    exact_radio(4, off);
}

static void competing_shutdown(void)
{
    reset_delivery();
    // Two simultaneous authors must converge through the ordinary per-key
    // order. A losing sender becomes a receiver for the winner's operation.
    group_pref_t first_off = share_off();
    tracker_group_t *b = &nodes[1].group;
    nodes[1].edit_ms += 1000;
    group_edit_t batch[] = {{PREF_TIMEOUT, 10}, {PREF_RADIO, 0}};
    assert(group_save_edits(b, batch, 2, false));
    group_pref_t winner = *group_revision(b, PREF_RADIO);
    assert(winner.edited_ms > first_off.edited_ms);
    delivery_run(7000);
    assert(group_shutdown_status(b).confirmed == 7);
    for (unsigned i = 0; i < 8; ++i) {
        tracker_group_t *g = &nodes[i].group;
        assert(!group_radio_enabled(g) && group_value(g, PREF_TIMEOUT) == 10);
        assert(group_value(g, PREF_BRIGHTNESS) == 17 && !group_value(g, PREF_MOTION));
        assert(group_revision(g, PREF_BRIGHTNESS)->writer == nodes[0].id);
        exact_radio(i, winner);
    }
}

static group_pref_t share_alone(void)
{
    sim_init(&air, 1);
    occupied = lose_ack = lose_receipt = 0;
    snapshot_only = false;
    nodes[0].restore = restore;
    sim_boot(&nodes[0]);
    tracker_group_t *a = &nodes[0].group;
    assert(group_create(a, table, "Table") && a->auth_tag);
    assert(group_save(a, PREF_RADIO, 0));
    assert(group_shutdown_status(a).state == GROUP_SHUTDOWN_SENDING);
    return *group_revision(a, PREF_RADIO);
}

static void empty_shutdown(void)
{
    tracker_group_t *a = &nodes[0].group;
    group_pref_t off = share_alone();
    delivery_run(3000);
    assert(group_radio_enabled(a));
    occupied = 1;
    delivery_run(13000); // A local interlock restarts the search.
    occupied = 0;
    delivery_run(3000);
    assert(group_radio_enabled(a));
    sim_boot(&nodes[0]); // Reboot also needs a fresh search.
    delivery_run(3000);
    assert(group_radio_enabled(a));
    delivery_run(1500);
    sim_boot(&nodes[0]);
    group_shutdown_status_t d = group_shutdown_status(a);
    assert(d.state == GROUP_SHUTDOWN_DONE && !d.known && !d.confirmed);
    assert(!group_radio_enabled(a) && a->saved.id == table && !a->saved.radio_local_off);
    exact_radio(0, off);

    // Two queued broadcasts far apart are insufficient, as are interrupted
    // attempts. A failed search stays available for an explicit retry.
    off = share_alone();
    group_shutdown_tick(a, 0, false);
    group_shutdown_tick(a, 3300, false);
    assert(group_radio_enabled(a));
    nodes[0].fail_send = true;
    group_shutdown_tick(a, 4100, false);
    nodes[0].fail_send = false;
    group_shutdown_tick(a, 4900, false);
    assert(group_radio_enabled(a));
    nodes[0].fail_send = true;
    group_shutdown_tick(a, 12000, false);
    assert(group_shutdown_status(a).state == GROUP_SHUTDOWN_PARTIAL && group_radio_enabled(a));
    nodes[0].fail_send = false;
    sim_boot(&nodes[0]);
    delivery_run(5000);
    assert(group_radio_enabled(a) && group_shutdown_retry(a));
    delivery_run(4500);
    assert(!group_radio_enabled(a) && !group_shutdown_status(a).confirmed);
    exact_radio(0, off);

    // The release itself must be durable. Never stop on a failed write.
    off = share_alone();
    nodes[0].fail_store = true;
    delivery_run(5100);
    assert(group_radio_enabled(a) && a->saved.radio_pending && a->storage_error);
    nodes[0].fail_store = false;
    delivery_run(8500);
    assert(group_shutdown_status(a).state == GROUP_SHUTDOWN_PARTIAL);
    assert(group_shutdown_finish(a));
    delivery_run(100);
    assert(!group_radio_enabled(a));
    exact_radio(0, off);
}

static void discovered_shutdown(void)
{
    // Start with a genuine paired identity but no remembered seats here.
    // A late peer's authenticated busy reply must defeat the empty search,
    // even if its roster write fails and an unrelated save later succeeds.
    reset_delivery();
    tracker_group_t *a = &nodes[0].group, *b = &nodes[1].group;
    for (unsigned i = 1; i < 8; ++i) sim_off(&nodes[i]);
    group_saved_t empty = a->saved;
    empty.delivery = (group_delivery_t){0};
    assert(group_commit(a, &empty));
    assert(group_save(a, PREF_RADIO, 0));
    group_pref_t off = *group_revision(a, PREF_RADIO);
    delivery_run(2100);
    assert(!group_shutdown_status(a).known);
    sim_boot(&nodes[1]);
    occupied = 1u << 1;
    nodes[0].fail_store = true;
    delivery_run(1000);
    assert(a->storage_error && group_shutdown_status(a).known == 1);
    assert(!group_shutdown_status(a).confirmed && !group_shutdown_finish(b));
    sim_off(&nodes[1]);
    nodes[0].fail_store = false;
    assert(group_checkpoint(a) && !a->storage_error);
    delivery_run(10000);
    sim_boot(&nodes[0]);
    group_shutdown_status_t d = group_shutdown_status(a);
    assert(d.state == GROUP_SHUTDOWN_PARTIAL && d.known == 1 && !d.confirmed);
    assert(group_radio_enabled(a));
    exact_radio(0, off);
}

static void known_shutdown(void)
{
    reset_delivery();
    tracker_group_t *a = &nodes[0].group;
    group_pref_t off = share_off();
    for (unsigned i = 1; i < 8; ++i) sim_off(&nodes[i]);
    delivery_run(13000);
    group_shutdown_status_t d = group_shutdown_status(a);
    assert(d.state == GROUP_SHUTDOWN_PARTIAL && d.known == 7 && !d.confirmed);
    assert(group_radio_enabled(a) && group_shutdown_later(a));
    assert(group_forget(a));
    sim_boot(&nodes[0]);
    group_shutdown_tick(a, 60000, false);
    assert(group_radio_enabled(a) && a->saved.delivery.deferred);
    assert(group_shutdown_status(a).state == GROUP_SHUTDOWN_PARTIAL);
    assert(!group_shutdown_retry(a) && group_shutdown_finish(a));
    group_shutdown_tick(a, 60100, false);
    assert(!group_radio_enabled(a));
    exact_radio(0, off);

    // An extra authenticated seat exceeds the receipt list. Seven saved
    // replies cannot then authorize an automatic stop.
    reset_delivery();
    share_off();
    delivery_run(800);
    assert(ack.len);
    uint64_t extra = nodes[7].id + 1;
    size_t body = ack.len - GROUP_TAG_SIZE;
    assert(wifi_auth_tag(&syncs[0], extra, ack.bytes, body, ack.bytes + body));
    group_receive(a, extra, ack.bytes, ack.len);
    assert(a->saved.delivery.overflow);
    unsigned writes = nodes[0].commits;
    group_receive(a, extra, ack.bytes, ack.len);
    assert(nodes[0].commits == writes);
    delivery_run(13000);
    d = group_shutdown_status(a);
    assert(d.state == GROUP_SHUTDOWN_PARTIAL && d.known == 8 && d.confirmed == 7);
    assert(group_radio_enabled(a));
}

static void finish_while_sending(void)
{
    reset_delivery();
    tracker_group_t *a = &nodes[0].group;
    group_pref_t off = share_off();
    nodes[0].fail_store = true;
    assert(!group_shutdown_finish(a) && !a->saved.delivery.finish);
    nodes[0].fail_store = false;
    assert(group_shutdown_finish(a) && !group_shutdown_finish(a));
    sim_boot(&nodes[0]);
    group_shutdown_tick(a, 50, true);
    assert(group_radio_enabled(a)); // Finishing never overrides protected work.
    group_shutdown_tick(a, 100, false);
    group_shutdown_status_t d = group_shutdown_status(a);
    assert(!group_radio_enabled(a) && d.known == 7 && !d.confirmed);
    exact_radio(0, off);
}

// Repeat the paired simulation with one-shot power commands. "Done" models
// the board cutting its own supply. The initiating board must be last.
static uint64_t power_nonce(void)
{
    static uint64_t next = UINT64_C(0xe621938701932147);
    return next++;
}

static void power_rounds(unsigned ms, unsigned *drop)
{
    while (ms) {
        unsigned dt = ms > 50 ? 50 : ms;
        ms -= dt;
        for (unsigned i = 0; i < 8; ++i) {
            sim_node_t *n = &nodes[i];
            if (!n->on) continue;
            group_tick(&n->group, n->ms += dt);
            group_power_off_tick(&n->group, n->ms, occupied & (1u << i), power_nonce);
            if (i && group_power_off_status(&n->group).state == GROUP_SHUTDOWN_DONE)
                sim_off(n);
        }
        while (air.pending) {
            sim_frame_t f = sim_take(&air, 0);
            if (f.bytes[3] == POWER_ACCEPT && drop && *drop) {
                --*drop;
                continue;
            }
            sim_deliver(&air, &f);
        }
        if (group_power_off_status(&nodes[0].group).state == GROUP_SHUTDOWN_DONE)
            for (unsigned i = 1; i < 8; ++i) assert(!nodes[i].on);
    }
}

static void power_delivery(void)
{
    reset_delivery();
    tracker_group_t *a = &nodes[0].group;
    assert(!group_power_off_start(a, 0, 0));
    assert(group_power_off_start(a, power_nonce(), 0));
    occupied = 1u << 1;
    unsigned drop = 6;
    power_rounds(4500, &drop);
    group_shutdown_status_t s = group_power_off_status(a);
    assert(!drop && s.known == 7 && s.confirmed == 6 && s.busy == 1);
    assert(s.state == GROUP_SHUTDOWN_SENDING && nodes[1].on);
    occupied = 0;
    power_rounds(5000, NULL);
    s = group_power_off_status(a);
    assert(s.state == GROUP_SHUTDOWN_DONE && s.confirmed == 7 && !s.busy);
    for (unsigned i = 0; i < 8; ++i) {
        assert(!memcmp(nodes[i].flash, paired[i].bytes, paired[i].len));
        sim_boot(&nodes[i]);
        assert(group_radio_enabled(&nodes[i].group));
        assert(group_power_off_status(&nodes[i].group).state == GROUP_SHUTDOWN_IDLE);
    }

    // One missing member. The others need not return to answer the retry.
    assert(group_power_off_start(a, power_nonce(), 0));
    sim_connect(&air, 0, 1, false);
    power_rounds(13000, NULL);
    s = group_power_off_status(a);
    assert(s.state == GROUP_SHUTDOWN_PARTIAL && s.confirmed == 6 && nodes[1].on);
    sim_connect(&air, 0, 1, true);
    assert(group_power_off_retry(a, nodes[0].ms));
    power_rounds(7500, NULL);
    assert(group_power_off_status(a).state == GROUP_SHUTDOWN_DONE);

    reset_delivery();
    assert(group_power_off_start(a, power_nonce(), 0));
    nodes[0].fail_send = true;
    power_rounds(13000, NULL);
    assert(group_power_off_status(a).state == GROUP_SHUTDOWN_PARTIAL);
    assert(group_power_off_finish(a));
    assert(group_power_off_status(a).state == GROUP_SHUTDOWN_DONE);
}

static sim_frame_t power_frame(unsigned i, uint32_t now, bool busy, unsigned kind)
{
    tracker_group_t *g = &nodes[i].group;
    g->now = now;
    group_power_off_tick(g, now, busy, power_nonce);
    assert(air.pending == 1);
    sim_frame_t f = sim_take(&air, 0);
    assert(f.bytes[3] == kind);
    return f;
}

static void power_replay(void)
{
    reset_delivery();
    tracker_group_t *a = &nodes[0].group, *b = &nodes[1].group;
    assert(group_power_off_start(a, power_nonce(), 0));
    sim_frame_t ask = power_frame(0, 0, false, POWER_OFFER);
    // Invalid tag, missing tag, changed sender, wrong group and no paired key.
    sim_frame_t bad = ask;
    bad.bytes[GROUP_WIRE_HEADER] ^= 1;
    sim_deliver(&air, &bad);
    group_receive(b, ask.source, ask.bytes, ask.len - GROUP_TAG_SIZE);
    group_receive(b, nodes[2].id, ask.bytes, ask.len);
    bad = ask;
    bad.bytes[4] ^= 1;
    sim_deliver(&air, &bad);
    assert(group_power_off_status(b).state == GROUP_SHUTDOWN_IDLE);
    b->auth_tag = NULL;
    assert(!group_power_off_available(b));
    sim_deliver(&air, &ask);
    assert(group_power_off_status(b).state == GROUP_SHUTDOWN_IDLE);
    sim_boot(&nodes[1]);

    sim_deliver(&air, &ask);
    sim_frame_t ready = power_frame(1, 50, false, POWER_READY);
    sim_deliver(&air, &ready);
    sim_frame_t grant = power_frame(0, 700, false, POWER_OFFER);
    sim_deliver(&air, &grant);
    sim_frame_t accepted = power_frame(1, 750, false, POWER_ACCEPT);
    sim_deliver(&air, &accepted);
    sim_deliver(&air, &accepted);
    assert(group_power_off_status(a).confirmed == 1);
    // Work began during the final burst. No delayed cut after it clears.
    sim_frame_t busy = power_frame(1, 800, true, POWER_BUSY);
    sim_deliver(&air, &busy);
    assert(!group_power_off_status(a).confirmed);
    group_power_off_tick(b, 5000, false, power_nonce);
    assert(group_power_off_status(b).state == GROUP_SHUTDOWN_IDLE);

    // Replaying the entire captured conversation after a boot only produces
    // a new challenge. Neither the old grant nor the old ACK can answer it.
    sim_boot(&nodes[1]);
    sim_deliver(&air, &grant);
    assert(group_power_off_status(b).state == GROUP_SHUTDOWN_IDLE);
    sim_deliver(&air, &ask);
    sim_frame_t fresh = power_frame(1, 100, false, POWER_READY);
    assert(memcmp(fresh.bytes, ready.bytes, ready.len));
    sim_deliver(&air, &grant);
    sim_deliver(&air, &accepted);
    assert(!group_power_off_status(a).confirmed); // A stale ACK cannot undo Busy.
    power_frame(1, 800, false, POWER_READY);
    group_power_off_tick(b, 14000, false, power_nonce);
    sim_deliver(&air, &grant);
    assert(group_power_off_status(b).state == GROUP_SHUTDOWN_IDLE);

    // Cancel while waiting for a grant. A late grant cannot revive it.
    sim_deliver(&air, &ask);
    group_power_off_cancel(a);
    sim_flush(&air);
    sim_deliver(&air, &grant);
    assert(group_power_off_status(a).state == GROUP_SHUTDOWN_IDLE);
    assert(group_power_off_status(b).state == GROUP_SHUTDOWN_IDLE);
    sim_deliver(&air, &ask);
    assert(group_forget(b));
    assert(group_power_off_status(b).state == GROUP_SHUTDOWN_IDLE);
}

static void power_drain_timing(bool late)
{
    reset_delivery();
    tracker_group_t *a = &nodes[0].group, *b = &nodes[1].group;
    // One active recipient. Exercise delivery after discovery, with the
    // receive callback still seeing the preceding service time on both ends.
    memset(a->saved.delivery.known, 0, sizeof(a->saved.delivery.known));
    a->saved.delivery.known[0] = b->device;
    assert(group_power_off_start(a, power_nonce(), 0));
    power_frame(0, 0, false, POWER_OFFER);
    power_frame(0, 1200, false, POWER_OFFER);
    sim_frame_t ask = power_frame(0, 2400, false, POWER_OFFER);
    b->now = 2400;
    sim_deliver(&air, &ask);
    sim_frame_t ready = power_frame(1, 2450, false, POWER_READY);
    sim_deliver(&air, &ready);
    sim_frame_t grant = power_frame(0, 3200, false, POWER_OFFER);
    sim_deliver(&air, &grant); // Receiver still sees 2450.
    sim_frame_t accepted = power_frame(1, 3950, false, POWER_ACCEPT);
    sim_deliver(&air, &accepted); // Sender still sees 3200.
    power_frame(0, 4700, false, POWER_OFFER);
    power_frame(1, 4700, false, POWER_ACCEPT);
    assert(group_power_off_status(b).state == GROUP_SHUTDOWN_RECEIVING);
    power_frame(0, 5400, false, POWER_OFFER);
    assert(group_power_off_status(a).state == GROUP_SHUTDOWN_SENDING);
    if (late) {
        // Neither gap stalls the service loop for two seconds, but the
        // receiver has run out of time to report a failed power cut.
        group_power_off_tick(b, 5950, false, power_nonce);
        assert(group_power_off_status(b).state == GROUP_SHUTDOWN_IDLE);
        sim_flush(&air);
        assert(group_power_off_status(a).busy == 1);
        return;
    }
    group_power_off_tick(b, 5600, false, power_nonce);
    assert(group_power_off_status(b).state == GROUP_SHUTDOWN_DONE);
    power_frame(0, 6700, false, POWER_OFFER);
    assert(group_power_off_status(a).state == GROUP_SHUTDOWN_SENDING);
    group_power_off_tick(a, 7700, false, power_nonce);
    assert(group_power_off_status(a).state == GROUP_SHUTDOWN_DONE);
}

static void power_cut_failed(void)
{
    reset_delivery();
    tracker_group_t *a = &nodes[0].group, *b = &nodes[1].group;
    assert(group_power_off_start(a, power_nonce(), 0));
    sim_frame_t ask = power_frame(0, 0, false, POWER_OFFER);
    sim_deliver(&air, &ask);
    sim_frame_t ready = power_frame(1, 50, false, POWER_READY);
    sim_deliver(&air, &ready);
    sim_frame_t grant = power_frame(0, 700, false, POWER_OFFER);
    sim_deliver(&air, &grant);
    sim_frame_t accepted = power_frame(1, 750, false, POWER_ACCEPT);
    sim_deliver(&air, &accepted);
    power_frame(0, 1400, false, POWER_OFFER);
    assert(group_power_off_status(a).confirmed == 1);
    group_power_off_tick(b, 2400, false, power_nonce);
    assert(group_power_off_status(b).state == GROUP_SHUTDOWN_DONE);
    group_power_off_failed(b);
    assert(group_power_off_status(b).state == GROUP_SHUTDOWN_IDLE);
    assert(air.pending == 1);
    sim_flush(&air);
    sim_deliver(&air, &accepted);
    group_shutdown_status_t s = group_power_off_status(a);
    assert(!s.confirmed && s.busy == 1);
}

static void power_expiry(void)
{
    reset_delivery();
    tracker_group_t *a = &nodes[0].group, *b = &nodes[1].group;
    assert(group_power_off_start(a, power_nonce(), 0));
    sim_frame_t ask = power_frame(0, 0, false, POWER_OFFER);
    sim_deliver(&air, &ask);
    group_power_off_cancel(a);
    assert(sim_take(&air, 0).bytes[3] == POWER_CANCEL); // Lost on every link.
    assert(group_power_off_start(a, power_nonce(), 0));
    power_rounds(9000, NULL);
    assert(group_power_off_status(a).state == GROUP_SHUTDOWN_DONE);

    // A task stall after acceptance cannot trigger a shutdown on resume.
    reset_delivery();
    assert(group_power_off_start(a, power_nonce(), 0));
    power_rounds(900, NULL);
    assert(group_power_off_status(b).confirmed);
    group_power_off_tick(b, 60000, false, power_nonce);
    assert(group_power_off_status(b).state == GROUP_SHUTDOWN_IDLE);
    group_power_off_tick(a, 60000, false, power_nonce);
    assert(group_power_off_status(a).state == GROUP_SHUTDOWN_PARTIAL);

    // A new empty table still searches before finishing locally. Wrap the
    // monotonic service clock while searching.
    reset_delivery();
    for (unsigned i = 1; i < 8; ++i) sim_off(&nodes[i]);
    assert(group_forget(a) && group_create(a, table, "Table"));
    nodes[0].ms = UINT32_MAX - 1500;
    assert(group_power_off_start(a, power_nonce(), nodes[0].ms));
    power_rounds(3000, NULL);
    assert(group_power_off_status(a).state == GROUP_SHUTDOWN_SENDING);
    power_rounds(1000, NULL);
    assert(group_power_off_status(a).state == GROUP_SHUTDOWN_DONE);
}

static void shutdown_cases(void)
{
    power_drain_timing(false);
    power_drain_timing(true);
    power_cut_failed();
    power_expiry();
    power_delivery();
    power_replay();
    empty_shutdown();
    discovered_shutdown();
    known_shutdown();
    finish_while_sending();
    confirmed_shutdown();
    incomplete_shutdown();
    shutdown_authentication();
    competing_shutdown();
    puts("Empty discovery, early finish, overflow, eight paired seats, interlocks, loss, restart, replay and reunion passed");
}
