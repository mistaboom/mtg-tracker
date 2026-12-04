// The existing nine radios (eight seats and an adjacent table) run the
// production discovery planner, group codec, TLS enrollment and private sync.
// Only RF tuning, association, DHCP and flash are simulated.
#include "group_sim.h"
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
                          NULL, NULL, n->flash, n->len);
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
    assert(group_save(&nodes[1].group, PREF_BRIGHTNESS, 63));
    run(3000);
    assert(group_value(&nodes[0].group, PREF_BRIGHTNESS) == 63);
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
    // A public reply for the right ticket still cannot admit a waiting guest.
    tracker_group_t *g = &nodes[1].group;
    uint8_t req[20] = {'M','G',1,2};
    for (unsigned j = 0; j < 8; ++j) {
        req[4+j] = table >> (8*j);
        req[12+j] = g->saved.clock >> (8*j);
    }
    group_receive(&nodes[0].group, nodes[1].id, req, sizeof(req));
    sim_flush(&air);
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
    handoffs();
    assert(group_save(&nodes[3].group, PREF_BRIGHTNESS, 51));
    run(3000);
    assert(group_value(g, PREF_BRIGHTNESS) == 51);
    assert(group_value(&nodes[8].group, PREF_BRIGHTNESS) != 51);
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
    for (unsigned i = 0; i < SIM_NODES; ++i) wifi_sync_reset(&syncs[i]);
    puts("Eight private members, adjacent table, denial, offline opt-out, rotation, channel moves, hidden profiles and Forget passed");
}
