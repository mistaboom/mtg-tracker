#include "group_sim.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static sim_t air;
static sim_node_t *const node = air.node;
static const counter_list_t shield = {.used = 1, .items = {{"Shield", 1}}};

static transfer_t *tx(unsigned i) { return &node[i].transfer; }
static tracker_record_t *card(unsigned i) { return &node[i].tracker.active; }
static transfer_phase_t phase(unsigned i) { return tx(i)->saved.phase; }

static void table(unsigned count)
{
    sim_init(&air, count);
    const uint64_t id = UINT64_C(0x8bce501080a23311);
    assert(group_create(&node[0].group, id, "Table"));
    for (unsigned i = 0; i < count; ++i) {
        sim_enable_transfers(&node[i]);
        if (i) group_discover(&node[i].group, true);
    }
    sim_run(&air, 3000);
    for (unsigned i = 1; i < count; ++i) assert(group_join(&node[i].group, id));
    sim_run(&air, 3000);
    for (unsigned i = 0; i < count; ++i) assert(node[i].group.saved.id == id);
}

static unsigned copies(unsigned i, const char *name, uint8_t kind)
{
    int index = tracker_find_marker(card(i), name, kind);
    return index < 0 ? 0 : card(i)->markers[index].amount;
}

static void shields(unsigned sender, unsigned receiver)
{
    assert(copies(0, "Shield", MARK_COUNTER) == sender);
    assert(copies(1, "Shield", MARK_COUNTER) == receiver);
}

static void stock(unsigned count)
{
    while (count--) assert(tracker_add_marker(card(0), "Shield", MARK_COUNTER));
    assert(transfer_edit(tx(0), false));
}

static const transfer_offer_t *offer(unsigned i)
{
    for (unsigned j = 0; j < GROUP_PEERS; ++j) {
        const transfer_offer_t *o = &tx(i)->offers[j];
        if (o->ready && o->key.sender == node[0].id) return o;
    }
    return NULL;
}

static void send(const counter_list_t *selection)
{
    assert(transfer_send(tx(0), selection) == TX_OK);
    assert(transfer_locked(tx(0)) && phase(0) == TRANSFER_OFFERING);
    sim_run(&air, 5000);
    assert(offer(1));
}

static void claim(unsigned i)
{
    assert(offer(i));
    transfer_key_t key = offer(i)->key;
    assert(transfer_claim(tx(i), &key) == TX_OK);
    assert(transfer_locked(tx(i)) && phase(i) == TRANSFER_CLAIMING);
}

// Let only one direction through until a specific durable transition. Return
// the actual frame that caused it for duplicate, delayed and stale delivery.
// No knowledge of the transaction or group wire encoding is needed.
static sim_frame_t deliver_until(unsigned from, unsigned to, transfer_phase_t expected)
{
    assert(phase(to) != expected);
    for (unsigned step = 0; step < 200; ++step) {
        while (air.pending) {
            sim_frame_t f = sim_take(&air, 0);
            if (f.source != node[from].id) continue;
            f.recipients &= 1u << to;
            sim_deliver(&air, &f);
            if (phase(to) == expected) return f;
        }
        sim_tick(&air, 50);
    }
    assert(false);
    return (sim_frame_t){0};
}

static void finished(unsigned recipient)
{
    sim_run(&air, 6000);
    assert(phase(0) == TRANSFER_SENT && !transfer_locked(tx(0)));
    assert(phase(recipient) == TRANSFER_RECEIVED && !transfer_locked(tx(recipient)));
}

// With no other radio present a successful submission is still only an
// offer. The counters stay on the sender across retry, reboot and Cancel.
static void alone(void)
{
    table(1);
    stock(3);
    assert(tracker_shift_stats(card(0), 2, 2));
    assert(transfer_edit(tx(0), false));
    counter_list_t list;
    counter_inventory(card(0), &list);
    assert(list.used == 2 && transfer_send(tx(0), &list) == TX_OK);
    node[0].fail_send = true;
    sim_run(&air, 1200);
    assert(tx(0)->failed && !tx(0)->queued && !tx(0)->queued_parts);
    node[0].fail_send = false;
    sim_run(&air, 1200);
    assert(tx(0)->queued >= 2 && tx(0)->queued_parts == 3);
    sim_boot(&node[0]);
    assert(!tx(0)->queued && !tx(0)->failed && !tx(0)->queued_parts);
    sim_run(&air, 3000);
    assert(phase(0) == TRANSFER_OFFERING && !group_peer_count(&node[0].group));
    assert(tx(0)->queued >= 2 && tx(0)->queued_parts == 3);
    assert(counter_available(card(0), "Shield") == 3 && counter_available(card(0), "+1/+1") == 2);
    assert(transfer_cancel(tx(0)) == TX_OK);
    assert(transfer_send(tx(0), &shield) == TX_OK);
    assert(!tx(0)->queued && !tx(0)->failed && !tx(0)->queued_parts);
    assert(transfer_cancel(tx(0)) == TX_OK);
}

static void two_claims(void)
{
    table(3);
    assert(tracker_confirm_name(card(0), "Bird", TRACK_CREATURE));
    card(0)->quantity = 1;
    assert(tracker_add_marker(card(0), "Flying", MARK_ABILITY));
    assert(tracker_add_marker(card(0), "Flying", MARK_COUNTER));
    assert(tracker_add_marker(card(0), "Ward", MARK_ABILITY));
    assert(tracker_set_marker_value(card(0), tracker_find_marker(card(0), "Ward", MARK_ABILITY), 3));
    assert(tracker_set_base_stats(card(0), 2, 4));
    assert(tracker_shift_stats(card(0), 3, 1));
    assert(transfer_edit(tx(0), true));
    stock(2);
    assert(tracker_set_base_stats(card(2), 5, 8));
    assert(transfer_edit(tx(2), false));

    counter_list_t list;
    counter_inventory(card(0), &list);
    assert(list.used == 3 && counter_available(card(0), "Flying") == 1);
    assert(!counter_available(card(0), "Bird") && !counter_available(card(0), "Ward"));
    assert(counter_available(card(0), "+1/+1") == 1);
    send(&list);
    memset(&list, 0, sizeof(list)); // The caller's selection can be reused immediately.
    assert(transfer_send(tx(0), &shield) == TX_BUSY);
    claim(1);
    claim(2);
    // Both reservations guard their object even if a caller attempts a reset.
    tracker_reset(&node[0].tracker);
    assert(!transfer_edit(tx(0), true));
    tracker_reset(&node[2].tracker);
    assert(!transfer_edit(tx(2), true));
    shields(2, 0);
    assert(!card(2)->used && !card(2)->power_modifier);

    // The second tap reaches the sender first. Even a repeated claim or a
    // competing claim still in flight cannot win after this decision.
    sim_frame_t winner = deliver_until(2, 0, TRANSFER_ACCEPTED);
    sim_deliver(&air, &winner);
    assert(tx(0)->saved.key.recipient == node[2].id);
    assert(transfer_cancel(tx(0)) == TX_ALREADY_ACCEPTED);
    assert(!card(2)->used);
    finished(2);
    assert(phase(1) == TRANSFER_DECLINED && !offer(1));
    for (unsigned i = 0; i < 3; ++i) sim_boot(&node[i]);
    assert(card(0)->used == 2 && copies(0, "Ward", MARK_ABILITY) == 3);
    assert(copies(0, "Flying", MARK_ABILITY) == 1 && !counter_available(card(0), "Flying"));
    assert(card(0)->base_power == 2 && card(0)->base_toughness == 4);
    assert(card(0)->power_modifier == 2 && card(0)->toughness_modifier == 0);
    assert(!card(1)->used && !card(1)->power_modifier && !card(1)->toughness_modifier);
    assert(card(2)->mode == TRACK_UNNAMED && card(2)->quantity == 0);
    assert(card(2)->used == 2 && copies(2, "Flying", MARK_COUNTER) == 1);
    assert(copies(2, "Shield", MARK_COUNTER) == 2);
    assert(card(2)->base_power == 5 && card(2)->base_toughness == 8);
    assert(card(2)->power_modifier == 1 && card(2)->toughness_modifier == 1);
}

// Fill every seat. Even observers that miss the winning grant should close
// their offer when they hear the final receipt, well before local expiry.
static void full_table(void)
{
    table(GROUP_PEERS + 1);
    stock(2);
    assert(tracker_shift_stats(card(0), 1, 1) && transfer_edit(tx(0), false));
    counter_list_t mixed;
    counter_inventory(card(0), &mixed);
    assert(mixed.used == 2);
    for (unsigned round = 0; round < 2; ++round) {
        send(&mixed);
        for (unsigned i = 1; i <= GROUP_PEERS; ++i) {
            const transfer_offer_t *o = offer(i);
            assert(o && o->key.recipient == node[i].id);
            const counter_list_t *items = transfer_offer_selection(tx(i), &o->key);
            assert(items && items->used == mixed.used);
            for (unsigned j = 0; j < items->used; ++j) {
                assert(!strcmp(items->items[j].name, mixed.items[j].name));
                assert(items->items[j].amount == mixed.items[j].amount);
            }
        }
        if (!round) {
            assert(transfer_cancel(tx(0)) == TX_OK);
        } else {
            claim(1);
            deliver_until(1, 0, TRANSFER_ACCEPTED);
            deliver_until(0, 1, TRANSFER_CREDITED);
            for (unsigned i = 2; i <= GROUP_PEERS; ++i) assert(offer(i));
            deliver_until(1, 0, TRANSFER_SENT);
        }
        sim_flush(&air);
        for (unsigned i = 1; i <= GROUP_PEERS; ++i) {
            assert(!offer(i) && !transfer_locked(tx(i)));
            assert(copies(i, "Shield", MARK_COUNTER) == (round && i == 1 ? 2 : 0));
            assert(card(i)->power_modifier == (int)(round && i == 1));
        }
    }
    assert(phase(0) == TRANSFER_SENT && phase(1) == TRANSFER_RECEIVED);
    shields(0, 2);
}

static void cancel_first(void)
{
    table(3);
    stock(1);
    send(&shield);
    uint64_t id = tx(0)->saved.key.id;
    claim(1);
    sim_tick(&air, 1200); // Hold the claim in flight.
    assert(air.pending);
    assert(transfer_cancel(tx(0)) == TX_OK);
    assert(!transfer_locked(tx(0)) && phase(0) == TRANSFER_CANCELLED);
    sim_flush(&air); // The late claim cannot spend the released reservation.
    sim_run(&air, 3000);
    assert(!offer(1) && !offer(2));
    assert(phase(1) == TRANSFER_DECLINED);
    shields(1, 0);
    sim_boot(&node[0]);
    assert(phase(0) == TRANSFER_CANCELLED);
    send(&shield);
    assert(id != tx(0)->saved.key.id);

    // Lose every withdrawal. The sender is free to repurpose this object.
    // On reconnect the old pending claimant still needs a definite answer.
    claim(1);
    sim_connect(&air, 0, 1, false);
    air.pending = 0;
    assert(transfer_cancel(tx(0)) == TX_OK);
    uint64_t object = tx(0)->saved.object;
    tracker_reset(&node[0].tracker);
    assert(tracker_confirm_name(card(0), "Bird", TRACK_CREATURE));
    assert(transfer_edit(tx(0), true) && tx(0)->saved.object != object);
    stock(1);
    sim_boot(&node[0]);
    sim_boot(&node[1]);
    sim_run(&air, 15000);
    assert(phase(1) == TRANSFER_CLAIMING);
    assert(transfer_send(tx(0), &shield) == TX_OK);
    sim_connect(&air, 0, 1, true);
    sim_run(&air, 6000);
    assert(phase(0) == TRANSFER_OFFERING && phase(1) == TRANSFER_DECLINED);
    shields(1, 0);
    assert(transfer_cancel(tx(0)) == TX_OK);
}

static void lost_ack(void)
{
    table(GROUP_PEERS + 1);
    stock(2);
    send(&shield);
    claim(1);
    sim_frame_t old_claim = deliver_until(1, 0, TRANSFER_ACCEPTED);
    shields(1, 0);
    sim_frame_t old_grant = deliver_until(0, 1, TRANSFER_CREDITED);
    shields(1, 1);
    sim_tick(&air, 1200);
    air.pending = 0; // Lose the receipt. Neither peer hears any retries.
    sim_connect(&air, 0, 1, false);
    assert(transfer_cancel(tx(0)) == TX_ALREADY_ACCEPTED);
    sim_boot(&node[0]);
    sim_boot(&node[1]);
    sim_run(&air, 15000);
    assert(phase(0) == TRANSFER_ACCEPTED && phase(1) == TRANSFER_CREDITED);
    assert(transfer_cancel(tx(0)) == TX_ALREADY_ACCEPTED);
    shields(1, 1);
    sim_connect(&air, 0, 1, true);
    sim_deliver(&air, &old_grant);
    sim_frame_t old_ack = deliver_until(1, 0, TRANSFER_SENT);
    shields(1, 1);
    assert(transfer_cancel(tx(0)) == TX_ALREADY_ACCEPTED);

    // Keep the radio while a credited recipient repeats its receipt. A
    // quiet interval can expire without changing the saved handoff.
    assert(transfer_needs_radio(tx(0), tx(0)->now));
    assert(!transfer_needs_radio(tx(0), tx(0)->now + 3000));
    sim_deliver(&air, &old_ack);
    assert(transfer_needs_radio(tx(0), tx(0)->now));

    // Drop the confirmation back to the credited recipient. Its receipt
    // must be confirmable even after the sender starts the next transfer.
    air.pending = 0;
    assert(transfer_send(tx(0), &shield) == TX_OK);
    sim_boot(&node[0]);
    sim_boot(&node[1]);
    sim_run(&air, 6000);
    assert(phase(1) == TRANSFER_RECEIVED);
    shields(1, 1);
    assert(transfer_cancel(tx(0)) == TX_OK);
    sim_run(&air, 3000);

    uint64_t object = tx(1)->saved.object;
    tracker_reset(&node[1].tracker);
    assert(transfer_edit(tx(1), true) && tx(1)->saved.object != object);
    sim_boot(&node[1]);
    send(&shield);
    claim(1);
    sim_deliver(&air, &old_claim);
    sim_deliver(&air, &old_grant);
    assert(phase(0) == TRANSFER_OFFERING && phase(1) == TRANSFER_CLAIMING);
    shields(1, 0);
    deliver_until(1, 0, TRANSFER_ACCEPTED);
    sim_deliver(&air, &old_ack);
    sim_deliver(&air, &old_grant);
    assert(phase(0) == TRANSFER_ACCEPTED && phase(1) == TRANSFER_CLAIMING);
    shields(0, 0);
    finished(1);
    sim_boot(&node[0]);
    sim_boot(&node[1]);
    shields(0, 1);
}

static void capacity(void)
{
    table(3);
    stock(1);
    assert(tracker_shift_stats(card(0), 2, 2));
    card(0)->quantity = 2;
    assert(transfer_edit(tx(0), false));
    counter_list_t list;
    counter_inventory(card(0), &list);
    assert(list.used == 2 && counter_available(card(0), "+1/+1") == 2);
    assert(transfer_send(tx(0), &list) == TX_STACK);
    card(0)->quantity = 0;
    assert(transfer_edit(tx(0), false));
    send(&list);
    card(1)->quantity = 2;
    assert(transfer_edit(tx(1), false));
    assert(offer(1) && transfer_claim(tx(1), &offer(1)->key) == TX_STACK);
    card(1)->quantity = 0;
    for (unsigned i = 0; i < TRACKER_MARKERS; ++i)
        assert(tracker_add_numbered_ability(card(1), "Ward", i));
    assert(transfer_edit(tx(1), false));
    assert(offer(1) && transfer_claim(tx(1), &offer(1)->key) == TX_FULL);
    sim_run(&air, 3000);
    shields(1, 0);
    assert(phase(0) == TRANSFER_OFFERING && !transfer_locked(tx(1)));
    assert(card(0)->power_modifier == 2 && card(0)->toughness_modifier == 2);
    assert(card(1)->used == TRACKER_MARKERS && !card(1)->power_modifier && !card(1)->toughness_modifier);
    claim(2); // The rejection did not consume the offer.
    finished(2);
    shields(0, 0);
    assert(!card(0)->power_modifier && !card(0)->toughness_modifier);
    assert(copies(2, "Shield", MARK_COUNTER) == 1);
    assert(card(2)->power_modifier == 2 && card(2)->toughness_modifier == 2);
}

static void dedicated(void)
{
    table(2);
    assert(tracker_confirm_name(card(0), "Treasure", TRACK_NONCREATURE));
    card(0)->quantity = 3;
    assert(transfer_edit(tx(0), true));
    counter_list_t list;
    counter_inventory(card(0), &list);
    assert(!list.used);
    tracker_reset(&node[0].tracker);
    for (unsigned i = 0; i < 2; ++i) {
        assert(tracker_confirm_name(card(i), "Energy", TRACK_NONCREATURE));
        card(i)->quantity = i ? 0 : 7;
        assert(transfer_edit(tx(i), true));
    }
    counter_inventory(card(1), &list);
    assert(!list.used);
    counter_inventory(card(0), &list);
    assert(list.used == 1 && list.items[0].amount == 7 && !strcmp(list.items[0].name, "Energy"));
    list.items[0].amount = 4;
    send(&list);
    claim(1);
    finished(1);
    sim_boot(&node[0]);
    sim_boot(&node[1]);
    assert(card(0)->quantity == 3 && card(1)->quantity == 4);
    assert(!card(0)->used && !card(1)->used);
}

static void failures(void)
{
    table(2);
    stock(1);
    node[0].fail_store = true;
    assert(transfer_send(tx(0), &shield) == TX_STORAGE);
    sim_run(&air, 3000);
    assert(!offer(1) && !transfer_locked(tx(0)));
    node[0].fail_store = false;
    send(&shield);
    node[1].fail_store = true;
    assert(transfer_claim(tx(1), &offer(1)->key) == TX_STORAGE);
    sim_run(&air, 3000);
    assert(phase(0) == TRANSFER_OFFERING && !transfer_locked(tx(1)));
    node[1].fail_store = false;
    claim(1);
    node[0].fail_store = true;
    assert(transfer_cancel(tx(0)) == TX_STORAGE);
    sim_run(&air, 4000); // Neither failed decision can be announced.
    assert(phase(0) == TRANSFER_OFFERING && phase(1) == TRANSFER_CLAIMING);
    shields(1, 0);
    sim_boot(&node[0]);
    sim_boot(&node[1]);
    node[0].fail_store = false;
    node[1].fail_store = true;
    sim_run(&air, 4000);
    assert(phase(0) == TRANSFER_ACCEPTED && phase(1) == TRANSFER_CLAIMING);
    shields(0, 0);
    sim_boot(&node[0]);
    sim_boot(&node[1]);
    node[1].fail_store = false;
    node[1].fail_send = true;
    sim_run(&air, 4000);
    assert(phase(0) == TRANSFER_ACCEPTED && phase(1) == TRANSFER_CREDITED);
    shields(0, 1);
    unsigned writes = node[1].game_commits;
    sim_run(&air, 4000);
    assert(writes == node[1].game_commits);
    node[1].fail_send = false;
    node[0].fail_store = true; // A failed receipt save must not unlock either end.
    sim_run(&air, 3000);
    assert(phase(0) == TRANSFER_ACCEPTED && phase(1) == TRANSFER_CREDITED);
    node[0].fail_store = false;
    finished(1);
    node[1].fail_store = true;
    tracker_reset(&node[1].tracker);
    assert(!transfer_edit(tx(1), true));
    shields(0, 1);
    node[1].fail_store = false;
    sim_boot(&node[0]);
    sim_boot(&node[1]);
    shields(0, 1);
}

static void stale(void)
{
    table(2);
    stock(1);
    assert(transfer_send(tx(0), &shield) == TX_OK);

    // Record the entire conversation up to a visible offer, including any
    // liveness replies. Replay it after both trackers replace their objects.
    sim_frame_t history[SIM_QUEUE];
    unsigned count = 0;
    for (unsigned step = 0; step < 200 && !offer(1); ++step) {
        sim_tick(&air, 50);
        while (air.pending) {
            assert(count < SIM_QUEUE);
            history[count] = sim_take(&air, 0);
            sim_deliver(&air, &history[count++]);
        }
    }
    assert(offer(1));
    transfer_key_t old = offer(1)->key;
    // The sender is still offering. A fresh review on a replacement card
    // must not make an old Receive tap valid again.
    tracker_reset(&node[1].tracker);
    assert(transfer_edit(tx(1), true));
    sim_run(&air, 3000);
    assert(offer(1) && transfer_claim(tx(1), &old) != TX_OK);
    assert(transfer_cancel(tx(0)) == TX_OK);
    sim_run(&air, 3000);
    for (unsigned i = 0; i < 2; ++i) {
        tracker_reset(&node[i].tracker);
        assert(transfer_edit(tx(i), true));
        sim_boot(&node[i]);
    }
    stock(1);
    for (unsigned i = 0; i < count; ++i) sim_deliver(&air, &history[i]);
    assert(!offer(1) && transfer_claim(tx(1), &old) != TX_OK);
    sim_run(&air, 3000);
    assert(!offer(1));
    shields(1, 0);
}

static void uncertain(void)
{
    for (unsigned survived = 0; survived <= 1; ++survived) {
        table(2);
        stock(1);
        send(&shield);
        claim(1);
        node[0].fail_store = !survived;
        node[0].uncertain_store = true;
        sim_run(&air, 3000);
        assert(tx(0)->uncertain && phase(1) == TRANSFER_CLAIMING);
        node[0].fail_store = node[0].uncertain_store = false;
        assert(transfer_cancel(tx(0)) == TX_STORAGE);
        sim_run(&air, 3000);
        assert(phase(1) == TRANSFER_CLAIMING);
        shields(1, 0); // Neither side can announce a decision from RAM.
        sim_boot(&node[0]);
        if (survived) {
            assert(transfer_cancel(tx(0)) == TX_ALREADY_ACCEPTED);
            finished(1);
            shields(0, 1);
        } else {
            assert(transfer_cancel(tx(0)) == TX_OK);
            sim_run(&air, 3000);
            assert(phase(1) == TRANSFER_DECLINED);
            shields(1, 0);
        }
    }
}

static void corrupt_store(void)
{
    table(2);
    stock(1);
    send(&shield);
    claim(1);
    deliver_until(1, 0, TRANSFER_ACCEPTED);
    // An unreadable decision must never silently start a fresh transaction.
    sim_node_t *n = &node[0];
    transfer_t restored;
    tracker_state_t model = {0};
    unsigned writes = n->game_commits;
    for (size_t len = 1; len < n->game_len; ++len)
        assert(!transfer_init(&restored, &n->group, &model, 42, tx(0)->store, n, n->game_flash, len));
    uint8_t damaged[TRANSFER_STORE_MAX];
    memcpy(damaged, n->game_flash, n->game_len);
    damaged[n->game_len / 2] ^= 1;
    assert(!transfer_init(&restored, &n->group, &model, 42, tx(0)->store, n, damaged, n->game_len));
    assert(writes == n->game_commits);
    sim_boot(n);
    finished(1);
    shields(0, 1);
}

static void fragments(void)
{
    table(2);
    assert(tracker_shift_stats(card(0), 1, 1));
    for (unsigned i = 0; i < TRACKER_MARKERS; ++i) {
        char name[TRACKER_NAME_SIZE];
        memset(name, 'a' + i, sizeof(name) - 1);
        name[sizeof(name) - 1] = 0;
        assert(tracker_add_marker(card(0), name, MARK_COUNTER));
    }
    assert(transfer_edit(tx(0), false));
    counter_list_t list;
    counter_inventory(card(0), &list);
    assert(list.used == COUNTER_TYPES);
    assert(transfer_send(tx(0), &list) == TX_OK);
    sim_boot(&node[0]); // Restore a maximum-length selection and full model.
    for (unsigned batch = 0; batch < 20 && !offer(1); ++batch) {
        for (unsigned step = 0; step < 20; ++step) sim_tick(&air, 50);
        while (air.pending) {
            sim_frame_t f = sim_take(&air, air.pending - 1);
            sim_deliver(&air, &f);
            sim_deliver(&air, &f);
            if (offer(1)) assert(offer(1)->selection.used == COUNTER_TYPES);
        }
    }
    claim(1);
    finished(1);
    sim_boot(&node[0]);
    sim_boot(&node[1]);
    assert(!card(0)->used && !card(0)->power_modifier && !card(0)->toughness_modifier);
    assert(card(1)->used == TRACKER_MARKERS);
    for (unsigned i = 0; i < list.used; ++i)
        assert(counter_available(card(1), list.items[i].name) == 1);
    printf("Largest frame %zu B, sender and receiver records %zu and %zu B\n",
           air.largest_frame, node[0].game_len, node[1].game_len);
}

// Fixed sequence on every host. Keep a history of real broadcasts and replay
// them across many unrelated decisions, resets of the radio, and cold boots.
static unsigned draw(unsigned limit)
{
    static uint32_t seed = 38963;
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) % limit;
}

static void stress(void)
{
    enum { PLAYERS = GROUP_PEERS + 1, UNITS = 200 };
    table(PLAYERS);
    stock(UNITS);
    send(&shield);
    sim_frame_t history[SIM_QUEUE];
    unsigned count = 0, sends = 1;
    for (unsigned step = 0; step < 100000; ++step) {
        if (!draw(200)) sim_boot(&node[draw(PLAYERS)]);
        if (!draw(100)) {
            sim_node_t *n = &node[draw(PLAYERS)];
            n->fail_store = !n->fail_store;
        }
        if (!draw(100)) {
            sim_node_t *n = &node[draw(PLAYERS)];
            n->fail_send = !n->fail_send;
        }
        if (!draw(100)) {
            unsigned i = draw(PLAYERS), j = draw(PLAYERS);
            if (i != j) sim_connect(&air, i, j, draw(2));
        }
        for (unsigned i = 0; i < PLAYERS; ++i) {
            if (draw(30)) continue;
            transfer_t *t = tx(i);
            if (transfer_locked(t)) {
                if (draw(2)) transfer_cancel(t);
            } else if (copies(i, "Shield", MARK_COUNTER) && !draw(3)) {
                if (transfer_send(t, &shield) == TX_OK) ++sends;
            } else {
                for (unsigned j = 0; j < GROUP_PEERS; ++j) {
                    if (!t->offers[j].ready) continue;
                    transfer_claim(t, &t->offers[j].key);
                    break;
                }
            }
        }
        sim_tick(&air, 50);
        if (count && !draw(10)) sim_deliver(&air, &history[draw(count)]);
        while (air.pending && (air.pending > 10 || draw(4))) {
            sim_frame_t f = sim_take(&air, draw(air.pending));
            if (count < SIM_QUEUE) history[count++] = f;
            else if (!draw(50)) history[draw(count)] = f;
            if (draw(4)) sim_deliver(&air, &f);
        }
        unsigned total = 0;
        for (unsigned i = 0; i < PLAYERS; ++i) total += copies(i, "Shield", MARK_COUNTER);
        // At most PLAYERS / 2 disjoint pairs can have a unit in transit.
        assert(total <= UNITS && total >= UNITS - PLAYERS / 2);
    }
    for (unsigned i = 0; i < PLAYERS; ++i) {
        node[i].fail_store = node[i].fail_send = false;
        sim_boot(&node[i]);
        for (unsigned j = 0; j < i; ++j) sim_connect(&air, i, j, true);
        transfer_cancel(tx(i));
    }
    sim_run(&air, 30000);
    unsigned total = 0;
    for (unsigned i = 0; i < PLAYERS; ++i) {
        sim_boot(&node[i]);
        assert(!transfer_locked(tx(i)));
        total += copies(i, "Shield", MARK_COUNTER);
    }
    assert(total == UNITS && sends > 100);
    printf("%u sends, all %u counters accounted for after recovery\n", sends, total);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void (*run)(void); } cases[] = {
        {"alone", alone}, {"table", full_table}, {"claims", two_claims}, {"cancel", cancel_first}, {"receipt", lost_ack},
        {"capacity", capacity}, {"energy", dedicated}, {"failures", failures},
        {"stale", stale}, {"uncertain", uncertain}, {"storage", corrupt_store}, {"fragments", fragments},
        {"stress", stress},
    };
    bool ran = false;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        if (argc > 2 || (argc == 2 && strcmp(argv[1], cases[i].name))) continue;
        cases[i].run();
        printf("%s passed\n", cases[i].name);
        ran = true;
    }
    return ran ? 0 : 2;
}
