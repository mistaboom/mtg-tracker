// The existing nine radios (eight seats and an adjacent table) run the
// production discovery planner, group codec, TLS enrollment and private sync.
// Only RF tuning, association, DHCP and flash are simulated.
#include "group_sim.h"
#include "fw_peer.h"
#include "preference_clock.h"
#include "radio_plan.h"
#include "wifi_sync.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static sim_t air;
static sim_node_t *const nodes = air.node;
static wifi_sync_t syncs[SIM_NODES];
static radio_plan_t plans[SIM_NODES];
static network_state_t station[SIM_NODES];
static const uint64_t table = UINT64_C(0xabc1230000000001), adjacent = UINT64_C(0xdef1230000000001);
static wifi_network_t ap[] = {
    {.ssid="Same network", .bssid={2,0,0,0,0,1}, .channel=11},
    {.ssid="Same network", .bssid={2,0,0,0,0,2}, .channel=1}
};
static const char first[] = " tEsT.9![] \\~", second[] = "replacement #2", local[] = "Independent 7!";
static const char *password[] = {first, local};
static sim_frame_t history, rotation;


static bool contains(const uint8_t *p, size_t n, const void *bytes, size_t len)
{
    for (size_t i = 0; i + len <= n; ++i) if (!memcmp(p+i, bytes, len)) return true;
    return false;
}

static bool random_bytes(void *ctx, uint8_t *p, size_t len)
{
    (void)ctx;
    static uint32_t x = 12345;
    while (len--) {
        x = x * 1664525u + 1013904223u;
        *p++ = x >> 24;
    }
    return true;
}

static bool restore(sim_node_t *n, group_io_t io)
{
    unsigned i = n - nodes;
    plans[i] = (radio_plan_t){0};
    station[i] = NET_OFF;
    n->channel = 6;
    return wifi_sync_init(&syncs[i], &n->group, n->id, io, random_bytes,
                          NULL, n->flash, n->len);
}

static void hear(sim_node_t *n, const sim_frame_t *f)
{
    assert(!contains(f->bytes, f->len, first, strlen(first)));
    assert(!contains(f->bytes, f->len, second, strlen(second)));
    assert(!contains(f->bytes, f->len, local, strlen(local)));
    assert(!contains(f->bytes, f->len, ap[0].ssid, strlen(ap[0].ssid)));
    if (syncs[0].saved.revision) assert(!contains(f->bytes, f->len, syncs[0].saved.key, 32));
    if (f->source == nodes[2].id && f->bytes[1] == 'W' && syncs[2].saved.revision == 2)
        rotation = *f;
    if (!history.len && f->source == nodes[0].id && f->bytes[1] == 'W') history = *f;
    radio_plan_hear(&plans[n-nodes], &n->group, n->ms, f->channel, f->bytes, f->len);
}

static void service(sim_node_t *n)
{
    unsigned i = n - nodes;
    wifi_sync_t *w = &syncs[i];
    radio_plan_t *p = &plans[i];
    p->associated = station[i] == NET_ONLINE;
    p->associated_channel = p->associated ? n->channel : 0;
    bool transfer = transfer_locked(&n->transfer);
    for (unsigned j = 0; j < GROUP_PEERS; ++j) transfer |= n->transfer.offers[j].ready;
    bool busy = w->link.host && (w->link.status.state == PAIR_WAIT || w->link.status.state == PAIR_REQUEST);
    radio_action_t a = radio_plan_step(p, &n->group, n->ms, 1, 11, busy || transfer);
    n->channel = a.channel;
    station[i] = NET_OFF;
    const wifi_profile_t *profile = wifi_selected(w);
    if (!a.pause_station && profile && !w->saved.disabled) {
        station[i] = NET_NOT_FOUND;
        for (unsigned j = 0; j < 2; ++j) {
            if (profile->network.hidden ? strcmp(profile->network.ssid, ap[j].ssid) :
                                          memcmp(profile->network.bssid, ap[j].bssid, 6)) continue;
            station[i] = !strcmp(profile->password, password[j]) ? NET_ONLINE : NET_BAD_PASSWORD;
            if (station[i] == NET_ONLINE) n->channel = ap[j].channel;
        }
    }
    if (a.probe) n->group.io.send(n, (const uint8_t *)"MP\1", 3);
    wifi_sync_tick(w, n->ms, station[i] == NET_ONLINE, transfer);
}

static void run(uint32_t ms) { sim_run(&air, ms); }

static void request(unsigned i, unsigned sponsor)
{
    tracker_group_t *g = &nodes[i].group;
    group_discover(g, true);
    run(5000);
    bool found = false;
    for (unsigned k = 0; k < GROUP_NEARBY; ++k) found |= g->nearby[k].id == adjacent;
    assert(found);
    assert(group_join(g, table));
    for (int n = 0; n < 200 && syncs[sponsor].link.status.state != PAIR_REQUEST; ++n) run(50);
    assert(g->saved.joining == table && !g->saved.id && g->admission_pending);
    assert(syncs[i].link.status.state == PAIR_COMPARE);
    assert(syncs[sponsor].link.status.state == PAIR_REQUEST);
    assert(syncs[sponsor].link.status.peer == nodes[i].id);
}

static void enroll(unsigned i, unsigned sponsor)
{
    request(i, sponsor);
    wifi_sync_t *host = &syncs[sponsor];
    assert(wifi_decide(host, host->link.status.generation, syncs[i].link.status.code));
    run(12000);
    assert(nodes[i].group.saved.id == table && !nodes[i].group.admission_pending);
    assert(!memcmp(host->saved.key, syncs[i].saved.key, 32));
}

static void legacy(void)
{
    // Existing public membership, even with the identical full ID and name,
    // is read as untrusted. It cannot approve or consume a private update.
    sim_node_t *n = &nodes[8];
    assert(group_create(&n->group, table, "Table"));
    n->restore = restore;
    sim_boot(n);
    wifi_sync_tick(&syncs[8], 1, false, false);
    assert(syncs[8].link.status.state == PAIR_LEGACY);
    assert(!wifi_decide(&syncs[8], syncs[8].link.status.generation, "12345678"));
    group_receive(&n->group, history.source, history.bytes, history.len);
    assert(!wifi_selected(&syncs[8]));
    assert(group_forget(&n->group));
    // Independently creating the exact same ID still yields a different key.
    assert(group_create(&n->group, table, "Table"));
    group_receive(&n->group, history.source, history.bytes, history.len);
    assert(!wifi_selected(&syncs[8]));
    assert(group_forget(&n->group));
    assert(group_create(&n->group, adjacent, "Table"));
}

static void handoffs(void)
{
    sim_enable_transfers(&nodes[0]);
    sim_enable_transfers(&nodes[1]);
    transfer_t *a = &nodes[0].transfer, *b = &nodes[1].transfer;
    const counter_list_t shield = {.used = 1, .items = {{"Shield", 1}}};
    assert(tracker_add_marker(&nodes[0].tracker.active, "Shield", MARK_COUNTER));
    assert(transfer_edit(a, false));
    assert(transfer_send(a, &shield) == TX_OK);
    run(1500);
    // A reconciliation sweep becomes due while both players have controls.
    plans[0].last_search = nodes[0].ms - 300000;
    plans[1].last_search = nodes[1].ms - 300000;
    run(500);
    assert(nodes[0].channel == 11 && nodes[1].channel == 11);
    assert(transfer_cancel(a) == TX_OK);
    run(6000);
    assert(a->saved.phase == TRANSFER_CANCELLED);
    assert(transfer_send(a, &shield) == TX_OK);
    run(5000);
    const transfer_offer_t *offer = NULL;
    for (unsigned j = 0; j < GROUP_PEERS; ++j)
        if (b->offers[j].ready) offer = &b->offers[j];
    assert(offer && transfer_claim(b, &offer->key) == TX_OK);
    run(5000);
    assert(a->saved.phase == TRANSFER_SENT && b->saved.phase == TRANSFER_RECEIVED);
}

static pref_clock_t clocks[SIM_NODES];

static uint64_t clock_read(void *ctx, uint64_t group, uint64_t *until)
{
    sim_node_t *n = ctx;
    pref_clock_t c = clocks[n - nodes];
    *until = c.until;
    return pref_clock_read(c, group, n->ms);
}

static uint64_t edit_time(void *ctx)
{
    uint64_t until;
    return clock_read(ctx, ((sim_node_t *)ctx)->group.saved.id, &until);
}

static void clock_sample(void *ctx, uint64_t group, uint64_t time, uint64_t until)
{
    sim_node_t *n = ctx;
    pref_clock_peer(&clocks[n - nodes], group, n->ms, time, until);
}

static sim_frame_t clock_frame(unsigned kind)
{
    for (unsigned i = 0; i < air.pending; ++i) {
        sim_frame_t *f = &air.queue[i];
        if (!memcmp(f->bytes, "MC\1", 3) && f->bytes[3] == kind) return sim_take(&air, i);
    }
    assert(false);
    return (sim_frame_t){0};
}

static void bind_clock(unsigned i)
{
    syncs[i].clock = (wifi_clock_t){.ctx=&nodes[i], .read=clock_read, .sample=clock_sample};
    nodes[i].group.io.edit_time = edit_time;
}

static void migrated_clocks(void)
{
    // Two already-paired MW1 members, neither with an RTC mapping, router,
    // creator designation or edit clock. Reboot alone cannot invent an epoch.
    enum { PREFIX = 4 + 48 + 2 * 106 };
    sim_init(&air, 2);
    memset(clocks, 0, sizeof(clocks));
    for (unsigned i = 0; i < 2; ++i) {
        sim_node_t *n = &nodes[i];
        memcpy(n->flash, "MW\1", 3);
        memset(n->flash+4, 0x42, 32);
        n->len = PREFIX + sim_legacy_member(n->flash+PREFIX, table, nodes[0].id, 0);
        n->restore = restore;
        n->service = service;
        sim_boot(n);
        bind_clock(i);
    }
    sim_connect(&air, 0, 1, false);
    run(10000);
    assert(!edit_time(&nodes[0]) && !edit_time(&nodes[1]));
    sim_connect(&air, 0, 1, true);
    run(10000);
    assert(edit_time(&nodes[0]) >= PREF_TIME_RELATIVE);
    assert(edit_time(&nodes[1]) == edit_time(&nodes[0]));
    for (unsigned i = 0; i < 2; ++i) {
        // Remember the newly authenticated seat once. Clock calibration
        // and repeated synchronization still create no preference edits.
        assert(nodes[i].commits == 1);
        assert(nodes[i].group.saved.delivery.known[0] == nodes[1-i].id);
        assert(!group_revision(&nodes[i].group, PREF_BRIGHTNESS)->human);
    }

    // An isolated, later timeline may initially be too far ahead for the
    // public snapshot. Recalibrate through the private exchange and retry.
    sim_connect(&air, 0, 1, false);
    run(11000);
    clocks[1].time += 600000;
    uint64_t edited = edit_time(&nodes[1]) & ~UINT64_C(3); // 4 ms wire resolution
    assert(group_save(&nodes[1].group, PREF_BRIGHTNESS, 51));
    sim_connect(&air, 0, 1, true);
    run(12000);
    assert(edit_time(&nodes[1]) == edit_time(&nodes[0]));
    assert(group_revision(&nodes[0].group, PREF_BRIGHTNESS)->edited_ms == edited);

    // Lose both RTC references. An authenticated exchange must start
    // beyond the saved floor without refreshing the old edit.
    memset(clocks, 0, sizeof(clocks));
    for (unsigned i = 0; i < 2; ++i) {
        sim_boot(&nodes[i]);
        bind_clock(i);
    }
    run(10000);
    for (unsigned i = 0; i < 2; ++i) {
        assert(edit_time(&nodes[i]) > edited);
        assert(group_revision(&nodes[i].group, PREF_BRIGHTNESS)->edited_ms == edited);
    }
}

static void offline_clock(void)
{
    for (unsigned i = 0; i < 2; ++i) bind_clock(i);
    memset(clocks, 0, sizeof(clocks));
    clocks[0] = (pref_clock_t){table, PREF_TIME_RELATIVE, nodes[0].ms, PREF_TIME_UTC};
    unsigned commits = nodes[1].commits;
    wifi_sync_tick(&syncs[1], nodes[1].ms, false, false);
    sim_frame_t ask = clock_frame(1);
    sim_deliver(&air, &ask);
    sim_frame_t reply = clock_frame(2);
    assert(ask.len == 48 && reply.len == 64);
    sim_frame_t forged = reply;
    forged.bytes[32] ^= 1;
    sim_deliver(&air, &forged);
    forged = reply;
    forged.source++;
    sim_deliver(&air, &forged);
    assert(!edit_time(&nodes[1]));
    run(2000);
    sim_deliver(&air, &reply); // authentic but too late
    assert(!edit_time(&nodes[1]));
    sim_tick(&air, 1100);
    sim_deliver(&air, &reply); // stale challenge inside the new window
    assert(!edit_time(&nodes[1]));
    sim_flush(&air);
    assert(edit_time(&nodes[1]) == edit_time(&nodes[0]));
    assert(nodes[1].commits == commits);
}

static void offline_join(void)
{
    // Start over with no router or profile. A newly created table must
    // admit another tracker and continue sharing preferences offline.
    for (unsigned i = 0; i < SIM_NODES; ++i) wifi_sync_reset(&syncs[i]);
    sim_init(&air, 2);
    for (unsigned i = 0; i < 2; ++i) {
        nodes[i].restore = restore;
        nodes[i].service = service;
        nodes[i].hear = hear;
        sim_boot(&nodes[i]);
    }
    assert(group_create(&nodes[0].group, table, "Table"));
    group_discover(&nodes[1].group, true);
    run(8000);
    assert(group_join(&nodes[1].group, table));
    run(4000);
    assert(wifi_decide(&syncs[0], syncs[0].link.status.generation, syncs[1].link.status.code));
    run(10000);
    assert(nodes[1].group.saved.id == table && !wifi_selected(&syncs[1]));
    offline_clock();
    uint64_t edited = edit_time(&nodes[1]) & ~UINT64_C(3); // 4 ms wire resolution
    assert(group_save(&nodes[1].group, PREF_BRIGHTNESS, 63));
    run(3000);
    assert(group_value(&nodes[0].group, PREF_BRIGHTNESS) == 63);
    assert(group_revision(&nodes[0].group, PREF_BRIGHTNESS)->edited_ms == edited);
    // Later setup on a non-creator brings the offline table onto the AP.
    assert(wifi_edit(&syncs[1], &ap[0], second));
    run(45000);
    assert(syncs[0].saved.revision == 1 && !strcmp(wifi_selected(&syncs[0])->password, second));
}

// Continue with the two enrolled devices from offline_join. Only a local
// profile that has acquired an address may replace the table's working one.
static void hidden_network(void)
{
    wifi_sync_t *writer = &syncs[1], *peer = &syncs[0];
    wifi_network_t hidden = {.ssid=" Case sensitive 123456789012345 ", .hidden=true};
    assert(strlen(hidden.ssid) == 32);
    unsigned before = nodes[1].commits;
    assert(!wifi_edit(writer, &(wifi_network_t){.hidden=true}, second));
    assert(!wifi_edit(writer, &(wifi_network_t){.ssid="tab\tname", .hidden=true}, second));
    assert(!wifi_edit(writer, &(wifi_network_t){.ssid="x", .hidden=true, .open=true}, ""));
    assert(!wifi_edit(writer, &(wifi_network_t){.ssid="x", .hidden=true, .channel=1}, second));
    assert(!wifi_edit(writer, &(wifi_network_t){.ssid="x", .hidden=true, .bssid={2}}, second));
    assert(!wifi_edit(writer, &(wifi_network_t){.ssid="x"}, second));
    assert(!wifi_edit(writer, &hidden, "short"));
    assert(!wifi_edit(writer, &hidden, "z123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
    wifi_network_t too_long = hidden;
    too_long.ssid[32] = '!';
    assert(!wifi_edit(writer, &too_long, second));
    assert(nodes[1].commits == before);

    strcpy(ap[0].ssid, hidden.ssid);
    assert(wifi_edit(writer, &hidden, "incorrect"));
    sim_boot(&nodes[1]);
    run(8000);
    assert(writer->saved.pending && writer->saved.revision == 1);
    assert(!wifi_selected(peer)->network.hidden);
    assert(wifi_edit(writer, &hidden, second));
    run(50000);
    assert(!writer->saved.pending && writer->saved.revision == 2 && peer->saved.revision == 2);
    for (unsigned i = 0; i < 2; ++i) {
        sim_boot(&nodes[i]);
        const wifi_profile_t *profile = wifi_selected(&syncs[i]);
        assert(profile && !memcmp(&profile->network, &hidden, sizeof(hidden)));
        assert(!strcmp(profile->password, second));
        assert(group_value(&nodes[i].group, PREF_BRIGHTNESS) == 63);
    }
    // The v1 decoder requires a nonzero AP address, channel 1..14 and a
    // protected password. A reserved multicast marker meets those limits
    // without ever matching a real infrastructure AP on rollback.
    const uint8_t *local_record = nodes[1].flash + 4 + PAIR_GIFT_SIZE;
    assert(!memcmp(local_record, hidden.ssid, 33));
    assert((local_record[33] & 1) && local_record[39] == 1 && !local_record[40]);
    assert(!strcmp((const char *)local_record+41, second));
    assert(group_forget(&nodes[0].group) && group_forget(&nodes[1].group));
    sim_boot(&nodes[0]);
    sim_boot(&nodes[1]);
    assert(!wifi_selected(peer));
    assert(wifi_selected(writer)->network.hidden && !strcmp(wifi_selected(writer)->network.ssid, hidden.ssid));
}

// Old groups without a pairing secret still share logical edits. A public
// sender cannot introduce clock evidence or turn off a receiver's radio.
static void unpaired_settings(void)
{
    sim_init(&air, 2);
    sim_node_t *a = &nodes[0], *b = &nodes[1];
    a->len = sim_legacy_member(a->flash, table, b->id, MTG_FONT_DEFAULT);
    a->restore = restore;
    sim_boot(a);
    b->channel = a->channel;
    assert(group_create(&b->group, table, "Table"));
    a->edit_ms = b->edit_ms = PREF_TIME_UTC + 4000;
    assert(group_save(&b->group, PREF_BRIGHTNESS, 44));
    b->edit_ms = 0;
    assert(group_save(&b->group, PREF_RADIO, 0));
    run(3000);
    assert(group_value(&a->group, PREF_BRIGHTNESS) == 71 && group_radio_enabled(&a->group));
    assert(group_save(&a->group, PREF_MOTION, 0));
    const group_pref_t *edit = group_revision(&a->group, PREF_MOTION);
    assert(edit->human && edit->writer == a->id && !edit->edited_ms && !edit->order_ms);
    assert(group_save(&b->group, PREF_TIMEOUT, 5));
    run(3000);
    assert(group_value(&b->group, PREF_MOTION) == 0);
    assert(group_value(&a->group, PREF_TIMEOUT) == 5);
    sim_boot(a);
    assert(group_radio_enabled(&a->group) && group_value(&a->group, PREF_BRIGHTNESS) == 71);
}

// Replace only the embedded public record with a known historical MS1.
// A failed lazy upgrade and a subsequent successful Save must preserve
// the complete MW envelope, including two different profiles and pending work.
static void migrate_private(void)
{
    enum { PREFIX = 4 + 48 + 2 * 106 };
    sim_init(&air, 1);
    sim_node_t *n = &nodes[0];
    wifi_sync_t *w = &syncs[0];
    n->restore = restore;
    sim_boot(n);
    assert(group_create(&n->group, table, "Table"));
    assert(wifi_edit(w, &ap[0], first));
    wifi_sync_tick(w, 1, true, false);
    assert(w->saved.revision && !w->saved.pending);
    assert(wifi_edit(w, &ap[1], local));
    assert(wifi_enable(w, false));
    uint8_t prefix[PREFIX];
    memcpy(prefix, n->flash, sizeof(prefix));
    assert(!memcmp(prefix, "MW\1\3", 4));
    n->len = PREFIX + sim_legacy_member(n->flash + PREFIX, table, n->id, MTG_FONT_MONOSPACE);
    unsigned commits = n->commits;
    n->fail_store = true;
    sim_boot(n);
    assert(!group_save(&n->group, PREF_TIMEOUT, 5));
    assert(n->commits == commits && n->flash[PREFIX + 2] == 1);
    n->fail_store = false;
    sim_boot(n);
    assert(n->group.saved.id == table && !n->group.admission_pending);
    assert(group_value(&n->group, PREF_FONT) == MTG_FONT_MONOSPACE);
    assert(group_save(&n->group, PREF_TIMEOUT, 5));
    assert(n->commits == commits + 1 && n->flash[PREFIX + 2] == 2);
    assert(!memcmp(prefix, n->flash, sizeof(prefix)));
    sim_boot(n);
    assert(n->group.saved.id == table && !n->group.admission_pending);
    assert(group_value(&n->group, PREF_TIMEOUT) == 5);
    assert(group_value(&n->group, PREF_BRIGHTNESS) == 71);
    assert(w->saved.pending && w->saved.disabled);
    assert(!strcmp(w->saved.local.password, local) && !strcmp(w->saved.shared.password, first));
    assert(w->saved.revision == 1 && w->saved.writer == n->id);
    assert(!memcmp(w->saved.key, prefix + 4, 32));
}

// Use actual pairing keys for the firmware topic, including a full-size
// data frame. The generic message path must authenticate before delivery.
static unsigned delivered;
static void counted(void *ctx, uint64_t from, uint16_t topic, const uint8_t *data, size_t n)
{
    assert(from == nodes[0].id && topic == FW_PEER_TOPIC);
    assert(n == GROUP_MESSAGE_MAX - GROUP_TAG_SIZE && data[0] == 42);
    ++delivered;
}

static void authenticate_firmware(void)
{
    tracker_group_t *a = &nodes[0].group, *b = &nodes[1].group;
    group_io_t orig_a = a->io, orig_b = b->io;
    a->io.authenticated_topic = b->io.authenticated_topic = FW_PEER_TOPIC;
    b->io.message = counted;
    uint8_t block[GROUP_MESSAGE_MAX - GROUP_TAG_SIZE] = {42};
    assert(!air.pending && group_send(a, FW_PEER_TOPIC, block, sizeof block));
    sim_frame_t f = sim_take(&air, 0);
    assert(f.len == GROUP_FRAME_MAX);
    group_receive(b, nodes[2].id, f.bytes, f.len);
    group_receive(b, a->device, f.bytes, f.len - GROUP_TAG_SIZE);
    f.bytes[14] ^= 1;
    group_receive(b, a->device, f.bytes, f.len);
    f.bytes[14] ^= 1;
    assert(!delivered);
    group_receive(b, a->device, f.bytes, f.len);
    assert(delivered == 1);
    a->io = orig_a;
    b->io = orig_b;
}

// A public beacon can advertise a table, but possession of its ID and an
// observed valid tag cannot authorize a changed value, time or relay.
static void authenticate_settings(void)
{
    tracker_group_t *a = &nodes[0].group, *b = &nodes[1].group;
    assert(group_save(a, PREF_RADIO, 0));
    assert(!air.pending);
    group_tick(a, a->now);
    assert(air.pending == 1);
    sim_frame_t f = sim_take(&air, 0);
    assert(f.len == GROUP_REPLY_MAX - 16 + GROUP_TAG_SIZE);
    unsigned commits = nodes[1].commits;
    group_receive(b, nodes[2].id, f.bytes, f.len);
    group_receive(b, f.source, f.bytes, f.len - GROUP_TAG_SIZE);
    for (size_t i = 0; i < f.len; ++i) {
        f.bytes[i] ^= 1;
        group_receive(b, f.source, f.bytes, f.len);
        f.bytes[i] ^= 1;
    }
    assert(nodes[1].commits == commits && !b->saved.radio_pending);
    group_receive(b, f.source, f.bytes, f.len);
    assert(nodes[1].commits == commits + 1 && b->saved.radio_pending && group_radio_enabled(b));
    assert(group_save(b, PREF_RADIO, 1));
    group_receive(b, f.source, f.bytes, f.len);
    assert(!b->saved.radio_pending && group_value(b, PREF_RADIO));
    run(4000);
    for (unsigned i = 0; i < 8; ++i)
        assert(group_revision(&nodes[i].group, PREF_RADIO)->writer == nodes[1].id);
    printf("Paired snapshot %zu B, Join %u B, wrapped settings %zu B\n",
           f.len, GROUP_REPLY_MAX + GROUP_TAG_SIZE, nodes[1].len);
}

// Repeat the delayed relay with actual pairing keys and the wrapped NVS
// record. B must authenticate its own envelope around exactly A's bytes.
static void paired_relay(void)
{
    tracker_group_t *a = &nodes[0].group, *b = &nodes[1].group, *c = &nodes[2].group;
    // Only A starts with a reference. The other seven must learn it
    // through the real authenticated radio exchange before partition.
    memset(clocks, 0, sizeof(clocks));
    clocks[0] = (pref_clock_t){table, wifi_relative_origin(a), nodes[0].ms, PREF_TIME_UTC};
    for (unsigned i = 0; i < 8; ++i) bind_clock(i);
    run(5000);
    for (unsigned i = 0; i < 8; ++i) {
        uint64_t t = edit_time(&nodes[i]);
        assert(t >= PREF_TIME_RELATIVE && t < PREF_TIME_UTC);
        assert(t <= edit_time(&nodes[0]) + 100 && t + 100 >= edit_time(&nodes[0]));
    }
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned j = 2; j < 8; ++j) sim_connect(&air, i, j, false);
    assert(group_save(a, PREF_TIMEOUT, 2) && group_save(a, PREF_TIMEOUT, 5));
    assert(group_save(a, PREF_MOTION, 0));
    group_tick(a, a->now);
    sim_frame_t original = sim_take(&air, 0);
    sim_deliver(&air, &original);
    assert(group_value(b, PREF_TIMEOUT) == 5);
    sim_boot(&nodes[1]);
    clocks[1] = (pref_clock_t){0}; // Even loss of calibration cannot erase A's timestamp.
    bind_clock(1);
    assert(!edit_time(&nodes[1]));
    run(12000);
    assert(edit_time(&nodes[1]) > group_revision(b, PREF_TIMEOUT)->edited_ms);
    assert(group_save(c, PREF_TIMEOUT, 10));
    group_pref_t newer = *group_revision(c, PREF_TIMEOUT);
    assert(newer.counter < group_revision(b, PREF_TIMEOUT)->counter);
    assert(newer.edited_ms > group_revision(b, PREF_TIMEOUT)->edited_ms);
    sim_connect(&air, 1, 2, true);
    b->due = true;
    group_tick(b, b->now);
    sim_frame_t relay = sim_take(&air, 0);
    assert(relay.len == original.len && relay.len > GROUP_TAG_SIZE);
    size_t body = relay.len - GROUP_TAG_SIZE;
    assert(!memcmp(original.bytes, relay.bytes, body));
    assert(memcmp(original.bytes + body, relay.bytes + body, GROUP_TAG_SIZE));
    sim_deliver(&air, &relay);
    // Applying Motion proves C accepted the relay while rejecting stale Timeout.
    assert(!group_value(c, PREF_MOTION) && group_value(c, PREF_TIMEOUT) == 10);
    run(15000); // B is the sole bridge.
    for (unsigned i = 0; i < 8; ++i) {
        tracker_group_t *g = &nodes[i].group;
        const group_pref_t *v = group_revision(g, PREF_TIMEOUT);
        assert(v->value == 10 && v->writer == nodes[2].id && v->edited_ms == newer.edited_ms);
        assert(v->counter == newer.counter && v->order_ms == newer.order_ms);
        assert(!group_value(g, PREF_MOTION) && group_revision(g, PREF_MOTION)->writer == nodes[0].id);
    }
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned j = 2; j < 8; ++j) sim_connect(&air, i, j, true);
    run(4000);
    puts("Eight paired trackers converged through rebooted B. Only B's authentication tag changed.");
}

#include "group_shutdown_cases.inc"

int main(void)
{
    sim_init(&air, SIM_NODES);
    for (unsigned i = 0; i < SIM_NODES; ++i) {
        nodes[i].service = service;
        nodes[i].hear = hear;
        if (i != 8) {
            nodes[i].restore = restore;
            sim_boot(&nodes[i]);
        }
    }
    nodes[8].service = NULL;
    nodes[8].channel = 11;
    assert(wifi_edit(&syncs[0], &ap[0], first));
    assert(wifi_edit(&syncs[1], &ap[1], local));
    run(200);
    assert(station[0] == NET_ONLINE && station[1] == NET_ONLINE);
    assert(nodes[0].channel == 11 && nodes[1].channel == 1);
    assert(group_create(&nodes[0].group, table, "Table"));
    run(4000);
    // Receive an encrypted profile at a legacy radio on the same channel.
    assert(history.len);
    legacy();
    nodes[8].service = service;
    nodes[8].hear = hear;
    assert(wifi_edit(&syncs[8], &ap[1], local));
    run(5000);
    request(1, 0);
    // An unsigned request cannot reserve a slot. Even a correctly tagged
    // reply for the ticket cannot bypass a pending private grant.
    tracker_group_t *g = &nodes[1].group;
    uint8_t req[20 + GROUP_TAG_SIZE] = {'M','G',GROUP_SETTINGS_VERSION,2};
    for (unsigned j = 0; j < 8; ++j) {
        req[4+j] = table >> (8*j);
        req[12+j] = g->saved.clock >> (8*j);
    }
    assert(!air.pending);
    group_receive(&nodes[0].group, nodes[1].id, req, 20);
    assert(!air.pending);
    assert(wifi_auth_tag(&syncs[0], nodes[1].id, req, 20, req + 20));
    group_receive(&nodes[0].group, nodes[1].id, req, sizeof(req));
    assert(air.pending == 1 && air.queue[0].len == GROUP_REPLY_MAX + GROUP_TAG_SIZE);
    sim_frame_t reply = sim_take(&air, 0);
    group_receive(g, reply.source, reply.bytes, reply.len);
    assert(g->admission_pending && !g->saved.id);
    assert(wifi_decide(&syncs[0], syncs[0].link.status.generation, NULL));
    run(1000);
    assert(syncs[1].link.status.state == PAIR_DENIED && !wifi_selected(&syncs[1]));
    assert(group_forget(g));
    assert(!strcmp(wifi_selected(&syncs[1])->password, local));

    // Each newly trusted tracker can sponsor the next, independent of the creator.
    for (unsigned i = 1; i < 8; ++i) enroll(i, i-1);
    run(12000);
    for (unsigned i = 0; i < 8; ++i) {
        assert(station[i] == NET_ONLINE && nodes[i].channel == 11);
        assert(group_peer_count(&nodes[i].group) == 7);
        assert(!strcmp(wifi_selected(&syncs[i])->password, first));
    }
    capture_pairing();
    authenticate_firmware();
    authenticate_settings();
    paired_relay();
    handoffs();
    assert(group_save(&nodes[3].group, PREF_BRIGHTNESS, 51));
    run(3000);
    assert(group_value(g, PREF_BRIGHTNESS) == 51);
    assert(group_value(&nodes[8].group, PREF_BRIGHTNESS) != 51);
    // A local erase keeps membership, survives reboot and cannot be
    // undone by replaying the current group profile. The new revision
    // below must still reach this peer.
    nodes[4].fail_store = true;
    assert(!wifi_forget_networks(&syncs[4]) && wifi_selected(&syncs[4]));
    nodes[4].fail_store = false;
    assert(wifi_forget_networks(&syncs[4]));
    sim_boot(&nodes[4]);
    group_receive(&nodes[4].group, history.source, history.bytes, history.len);
    assert(nodes[4].group.saved.id == table && !wifi_selected(&syncs[4]));
    assert(!contains(nodes[4].flash, nodes[4].len, first, strlen(first)));
    assert(wifi_enable(&syncs[6], false));
    sim_boot(&nodes[6]);
    sim_off(&nodes[7]);
    assert(wifi_edit(&syncs[2], &ap[0], "bad entry"));
    run(1000);
    assert(station[2] == NET_BAD_PASSWORD && syncs[2].saved.revision == 1);
    assert(!strcmp(wifi_selected(&syncs[3])->password, first));
    password[0] = second;
    ap[0].channel = 3;
    assert(wifi_edit(&syncs[2], &ap[0], second));
    run(310000);
    sim_boot(&nodes[7]);
    // This is a newer revision, so only authentication can reject it.
    assert(rotation.len && syncs[7].saved.revision == 1);
    unsigned before = nodes[7].commits;
    group_receive(&nodes[7].group, nodes[3].id, rotation.bytes, rotation.len);
    rotation.bytes[rotation.len-1] ^= 1;
    group_receive(&nodes[7].group, rotation.source, rotation.bytes, rotation.len);
    assert(nodes[7].commits == before && syncs[7].saved.revision == 1);
    run(60000);
    for (unsigned i = 0; i < 8; ++i) {
        assert(!strcmp(wifi_selected(&syncs[i])->password, second));
        assert(syncs[i].saved.revision == 2);
        assert(station[i] == (i == 6 ? NET_OFF : NET_ONLINE));
        assert(nodes[i].channel == 3);
    }
    assert(!strcmp(wifi_selected(&syncs[8])->password, local));
    assert(wifi_enable(&syncs[6], true));
    run(1000);
    assert(station[6] == NET_ONLINE);
    unsigned commits = nodes[7].commits;
    group_receive(&nodes[7].group, history.source, history.bytes, history.len);
    history.bytes[history.len-1] ^= 1;
    group_receive(&nodes[7].group, history.source, history.bytes, history.len);
    assert(nodes[7].commits == commits);

    // A router move without an edit follows the BSSID. Then explicitly
    // select the adjacent same-name AP while the old one still works.
    ap[0].channel = 9;
    run(12000);
    for (unsigned i = 0; i < 8; ++i) assert(nodes[i].channel == 9);
    sim_off(&nodes[7]);
    password[1] = second;
    assert(wifi_edit(&syncs[3], &ap[1], second));
    run(320000);
    sim_boot(&nodes[7]);
    run(300000);
    for (unsigned i = 0; i < 8; ++i) {
        assert(syncs[i].saved.revision == 3);
        assert(wifi_selected(&syncs[i])->network.bssid[5] == 2);
    }

    assert(!strcmp(wifi_selected(&syncs[1])->password, second));
    nodes[1].fail_store = true;
    assert(!group_forget(g) && g->saved.id == table);
    nodes[1].fail_store = false;
    assert(group_forget(g));
    sim_boot(&nodes[1]);
    assert(!g->saved.id && !memcmp(syncs[1].saved.key, (uint8_t[32]){0}, 32));
    assert(!strcmp(wifi_selected(&syncs[1])->password, local));
    assert(!contains(nodes[1].flash, nodes[1].len, syncs[0].saved.key, 32));
    assert(group_forget(&nodes[7].group));
    sim_boot(&nodes[7]);
    assert(!wifi_selected(&syncs[7]));
    offline_join();
    hidden_network();
    migrate_private();
    unpaired_settings();
    migrated_clocks();
    shutdown_cases();
    for (unsigned i = 0; i < SIM_NODES; ++i) wifi_sync_reset(&syncs[i]);
    puts("Eight private members, adjacent table, denial, offline opt-out, rotation, channel moves, hidden profiles and Forget passed");
}
