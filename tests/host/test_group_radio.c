// Exercise the actual callback, queue handoff and radio lifecycle against a
// synchronous fake IDF. No RF, timing, or target heap measurements are implied.
#include "group_radio_stubs.h"
#include "../../main/group_radio.c"

bool host_entropy_active;
static int64_t now;
static unsigned delivered;
static const uint64_t station = UINT64_C(0x0102030405);

int64_t esp_timer_get_time(void) { return now; }

uint32_t esp_random(void)
{
    assert(rf != host_entropy_active);
    return 13;
}

bool group_active(const tracker_group_t *g)
{
    return g->discovering || g->saved.id || g->saved.joining;
}

static unsigned handoffs;
void group_receive(tracker_group_t *g, uint64_t source, const uint8_t *bytes, size_t len)
{
    if (group_frame_topic(bytes, len, TRANSFER_TOPIC)) {
        assert(!delivered);
        ++handoffs;
        return;
    }
    assert(!g && source == station && len == GROUP_FRAME_MAX && bytes[0] == delivered);
    ++delivered;
}

static void startup_failures(void)
{
    // Fail the one-time setup first, then each stage that repeats on restart.
    for (enum failure f = NETIF; f <= REGISTER; ++f) {
        fault = f;
        assert(!group_radio_set_active(true));
        assert(!driver && !rf && !espnow && host_entropy_active);
        fault = NONE;
        assert(!group_radio_set_active(true)); // Backoff still applies.
        now += 5000000;
    }
    // Peer count is diagnostic. Successful broadcast registration suffices.
    fault = COUNT_PEERS;
    assert(group_radio_set_active(true));
    assert(group_radio_set_active(false));
    fault = NONE;
    reported_peers = 0;
    assert(group_radio_set_active(true));
    assert(rf && espnow && !host_entropy_active);
}

static void queue_handoff(void)
{
    uint8_t bytes[GROUP_FRAME_MAX] = {0};
    esp_now_recv_info_t info = {.src_addr = mac};
    rx(NULL, bytes, 1);
    rx(&info, NULL, 1);
    rx(&info, bytes, -1);
    rx(&info, bytes, sizeof(bytes) + 1);
    for (unsigned i = 0; i < RX_DEPTH + 5; ++i) {
        bytes[0] = i;
        rx(&info, bytes, sizeof(bytes));
    }
    assert(!delivered && dropped == 5);
    // Even a saturated normal queue leaves space for an immediate claim.
    uint8_t claim[14] = {'M','G',1,5,[12]=0x54,0x43};
    rx(&info, claim, sizeof claim);
    group_radio_drain(NULL);
    assert(handoffs == 1 && delivered == GROUP_PEERS - 1);
    group_radio_drain(NULL);
    group_radio_drain(NULL);
    assert(delivered == RX_DEPTH);

    // A full firmware queue must neither displace nor precede ordinary frames.
    uint8_t packet[GROUP_FRAME_MAX] = {'M', 'G', 1, 5, [12] = 0x57, 0x46};
    for (unsigned j = 0; j < BULK_DEPTH + 1; ++j) rx(&info, packet, sizeof packet);
    assert(dropped == 6 && bulk->used == BULK_DEPTH);
    for (unsigned j = 0; j < RX_PER_TICK; ++j) {
        bytes[0] = j + RX_DEPTH;
        rx(&info, bytes, sizeof bytes);
    }
    group_radio_drain(NULL);
    assert(delivered == RX_DEPTH + RX_PER_TICK && bulk->used == BULK_DEPTH);
    xQueueReset(bulk);
    delivered = RX_DEPTH;

    assert(group_radio_send(NULL, bytes, sizeof(bytes)));
    assert(!group_radio_send(NULL, bytes, sizeof(bytes) + 1));
    fault = SEND;
    assert(!group_radio_send(NULL, bytes, 1));
    fault = NONE;
    rx(&info, bytes, sizeof(bytes)); // Must not survive radio restart.
}

static void shutdown_failures(void)
{
    reported_peers = 1;
    for (enum failure f = NOW_STOP; f <= DEINIT; ++f) {
        fault = f;
        assert(!group_radio_set_active(false));
        assert(!host_entropy_active && !dice_entropy_word() && !group_radio_nonce());
        assert(!group_radio_send(NULL, mac, 1));
        group_radio_drain(NULL);
        fault = NONE;
        now += 5000000;
        assert(group_radio_set_active(false));
        assert(!driver && host_entropy_active);
        assert(group_radio_set_active(true));
        group_radio_drain(NULL);
        assert(delivered == RX_DEPTH);
    }
}

static void suspend_during_scan(void)
{
    tracker_group_t g = {.device = 4, .saved.id = 123};
    assert(group_radio_scan() && group_radio_service(&g, 0, NULL, false));
    assert(rf && espnow && scan_in_progress);
    bool failed;
    fault = NOW_STOP;
    assert(!group_radio_suspend(&failed) && failed && !dice_entropy_word());
    fault = NONE;
    now += 5000000;
    assert(group_radio_suspend(&failed) && !failed);
    assert(!rf && !driver && !espnow && !scan_in_progress && !status.scanning);
    assert(host_entropy_active && dice_entropy_word() && !group_radio_send(NULL, mac, 1));
    assert(group_radio_suspend(&failed) && !failed);
    assert(g.saved.id == 123 && group_radio_service(&g, 20, NULL, false));
    assert(rf && espnow && !host_entropy_active && group_radio_send(NULL, mac, 1));
    assert(group_radio_suspend(&failed));
}

static void station_lifecycle(void)
{
    tracker_group_t g = {.device = 4};
    assert(group_radio_scan());
    assert(group_radio_service(&g, 0, NULL, true));
    assert(!scan_in_progress && status.scanning);
    assert(group_radio_service(&g, 10, NULL, false));
    assert(scan_in_progress && status.scanning);
    available[0] = (wifi_ap_record_t){.ssid="Table", .bssid={1}, .primary=1, .authmode=WIFI_AUTH_WPA2_PSK};
    available[1] = (wifi_ap_record_t){.ssid="Table", .bssid={2}, .primary=11, .authmode=WIFI_AUTH_WPA3_PSK};
    available[2] = (wifi_ap_record_t){.ssid="Unsupported", .primary=4, .authmode=WIFI_AUTH_WEP};
    found = 3;
    scan_in_progress = false;
    events[WIFI_EVENT](NULL, WIFI_EVENT, WIFI_EVENT_SCAN_DONE, &(wifi_event_sta_scan_done_t){.number=3});
    assert(group_radio_service(&g, 2000, NULL, false));
    assert(status.count == 2 && !status.scanning && !status.scan_error);
    assert(status.aps[0].channel == 1 && status.aps[1].channel == 11);
    assert(!strcmp(status.aps[0].ssid, status.aps[1].ssid));
    wifi_profile_t profile = {.network=status.aps[1], .password="synthetic wrong input"};
    assert(group_radio_service(&g, 2200, &profile, false));
    assert(attempts == 1 && status.state == NET_CONNECTING);
    assert(configured.sta.bssid_set && configured.sta.bssid[0] == 2 && configured.sta.scan_method == WIFI_ALL_CHANNEL_SCAN);
    events[WIFI_EVENT](NULL, WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED,
                       &(wifi_event_sta_disconnected_t){WIFI_REASON_AUTH_FAIL});
    assert(group_radio_service(&g, 3000, &profile, false));
    assert(status.state == NET_BAD_PASSWORD && !*status.ip && !group_radio_online(&profile));
    assert(!configured.sta.password[0] && !connecting);
    wifi_profile_t previous = profile;
    strcpy(profile.password, "synthetic! Z 42");
    assert(group_radio_service(&g, 3100, &profile, false));
    assert(attempts == 2 && !strcmp((char *)configured.sta.password, profile.password));
    associated_ap = available[0]; // Same visible name, wrong radio.
    events[WIFI_EVENT](NULL, WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, NULL);
    assert(group_radio_service(&g, 3450, &profile, false));
    assert(status.state == NET_CONNECTING && !group_radio_online(&profile));
    associated_ap = available[1];
    assert(group_radio_service(&g, 3800, &profile, false));
    assert(status.state == NET_ASSOCIATED && status.channel == 11 && !*status.ip);
    assert(!group_radio_online(&profile));
    // A stale netif address alone cannot be reported as a new lease.
    memcpy(&lease.ip.addr, (uint8_t[]){192,0,2,17}, 4);
    assert(group_radio_service(&g, 4200, &profile, false));
    assert(status.state == NET_ASSOCIATED);
    ip_event_got_ip_t got = {.esp_netif=&interface, .ip_info=lease};
    events[IP_EVENT](NULL, IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
    assert(group_radio_service(&g, 4600, &profile, false));
    assert(status.state == NET_ONLINE && !strcmp(status.ip,"192.0.2.17"));
    assert(group_radio_online(&profile) && !group_radio_online(&previous));
    associated_ap.primary = 3;
    assert(group_radio_service(&g, 5100, &profile, false));
    assert(status.channel == 3 && attempts == 2);
    events[IP_EVENT](NULL, IP_EVENT, IP_EVENT_STA_LOST_IP, NULL);
    assert(!group_radio_online(&profile));
    assert(group_radio_service(&g, 5500, &profile, false));
    assert(status.state == NET_ASSOCIATED && !*status.ip);
    assert(group_radio_scan());
    assert(group_radio_service(&g, 5600, &profile, false));
    assert(scan_in_progress);
    assert(group_radio_service(&g, 5700, &profile, true));
    assert(!scan_in_progress && status.scan_error);
    g.discovering = true;
    assert(group_radio_service(&g, 5800, NULL, false));
    assert(!connecting && !configured.sta.password[0] && current_channel == 1);
    g.discovering = false;
    assert(group_radio_service(&g, 6000, NULL, false));
    assert(!rf && status.state == NET_OFF && host_entropy_active);

    assert(group_radio_service(&g, 6100, &profile, false));
    events[WIFI_EVENT](NULL, WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED,
                       &(wifi_event_sta_disconnected_t){WIFI_REASON_NO_AP_FOUND});
    assert(group_radio_service(&g, 6200, &profile, false));
    assert(status.state == NET_NOT_FOUND && attempts == 3);
    assert(group_radio_service(&g, 26199, &profile, false));
    assert(attempts == 3);
    assert(group_radio_service(&g, 26200, &profile, false));
    assert(status.state == NET_CONNECTING && attempts == 4);
    // If the driver cannot discard its previous RAM profile, the owner
    // tears it down before any manual retune and can safely start again.
    g.discovering = true;
    fault = CLEAR_CONFIG;
    assert(!group_radio_service(&g, 26300, NULL, false));
    assert(!rf && !driver && host_entropy_active);
    fault = NONE;
    assert(group_radio_service(&g, 26400, NULL, false));
    assert(rf && current_channel == 1);
    g.discovering = false;
    assert(group_radio_service(&g, 26500, NULL, false));
}

static void run_scan(unsigned count, unsigned reported, bool error)
{
    tracker_group_t g = {.device = 4};
    assert(group_radio_scan());
    assert(!status.count && !status.unnamed_count && !status.outside_count && !status.unsupported_count);
    assert(group_radio_service(&g, 0, NULL, false));
    assert(scan_in_progress);
    found = count;
    scan_in_progress = false;
    events[WIFI_EVENT](NULL, WIFI_EVENT, WIFI_EVENT_SCAN_DONE,
                       &(wifi_event_sta_scan_done_t){.number=reported});
    assert(group_radio_service(&g, 3000, NULL, false));
    assert(!found && !status.scanning && status.scan_error == error);
    if (error)
        assert(!status.count && !status.unnamed_count && !status.outside_count && !status.unsupported_count);
    assert(group_radio_service(&g, 3100, NULL, false));
}

static void scan_results(void)
{
    run_scan(0, 0, false);
    assert(!status.count);
    run_scan(0, 2, true); // The driver lost a nonempty list.
    for (fault = SCAN_COUNT; fault <= SCAN_SHORT; ++fault) run_scan(1, 1, true);
    fault = NONE;
    // Filter before truncation. Unnamed, unsupported and out-of-range
    // records can occupy the entire first page in a busy venue.
    for (unsigned i = 0; i < MTG_AP_MAX; ++i)
        available[i] = (wifi_ap_record_t){.primary=6};
    available[0] = (wifi_ap_record_t){.ssid="Legacy", .primary=1, .authmode=WIFI_AUTH_WEP};
    available[1] = (wifi_ap_record_t){.ssid="Outside", .primary=14};
    available[MTG_AP_MAX] = (wifi_ap_record_t){.ssid="Lobby", .primary=3, .bssid={2}};
    run_scan(MTG_AP_MAX, MTG_AP_MAX, false);
    assert(!status.count && status.unnamed_count == MTG_AP_MAX-2);
    assert(status.outside_count == 1 && status.unsupported_count == 1);
    run_scan(0, 1, true); // Failed retry must discard all previous exclusions.
    run_scan(MTG_AP_MAX+1, MTG_AP_MAX+1, false);
    assert(status.count == 1 && status.aps[0].open && !status.aps[0].hidden);
    assert(!strcmp(status.aps[0].ssid, "Lobby"));
    assert(status.unnamed_count == MTG_AP_MAX-2 && status.outside_count == 1 && status.unsupported_count == 1);
    run_scan(0, 0, false);
    assert(!status.count && !status.unnamed_count && !status.outside_count && !status.unsupported_count);
}

static void hidden_station(void)
{
    tracker_group_t g = {.device = 4};
    wifi_profile_t profile = {.network={.ssid=" Case sensitive 123456789012345 ", .hidden=true},
                              .password="synthetic! 42"};
    assert(strlen(profile.network.ssid) == 32);
    assert(group_radio_service(&g, 0, &profile, false));
    assert(!configured.sta.bssid_set && !memcmp(configured.sta.bssid, (uint8_t[6]){0}, 6));
    assert(!memcmp(configured.sta.ssid, profile.network.ssid, 32));
    assert(configured.sta.scan_method == WIFI_ALL_CHANNEL_SCAN);
    assert(configured.sta.threshold.authmode == WIFI_AUTH_WPA2_PSK);
    assert(!strcmp((char *)configured.sta.password, profile.password));
    // Even with both callbacks and an address, reject the wrong name or open AP.
    associated_ap = (wifi_ap_record_t){.ssid="Other", .bssid={2,3}, .primary=6, .authmode=WIFI_AUTH_WPA2_PSK};
    events[WIFI_EVENT](NULL, WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, NULL);
    memcpy(&lease.ip.addr, (uint8_t[]){192,0,2,18}, 4);
    ip_event_got_ip_t got = {.esp_netif=&interface, .ip_info=lease};
    events[IP_EVENT](NULL, IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
    assert(group_radio_service(&g, 500, &profile, false) && !group_radio_online(&profile));
    memcpy(associated_ap.ssid, profile.network.ssid, sizeof(associated_ap.ssid));
    associated_ap.authmode = WIFI_AUTH_OPEN;
    assert(group_radio_service(&g, 1000, &profile, false) && !group_radio_online(&profile));
    associated_ap.authmode = WIFI_AUTH_WPA2_PSK;
    events[IP_EVENT](NULL, IP_EVENT, IP_EVENT_STA_LOST_IP, NULL);
    assert(group_radio_service(&g, 1500, &profile, false));
    assert(status.state == NET_ASSOCIATED && !group_radio_online(&profile));
    events[IP_EVENT](NULL, IP_EVENT, IP_EVENT_STA_GOT_IP, &got);
    assert(group_radio_service(&g, 2000, &profile, false));
    assert(group_radio_online(&profile) && status.channel == 6);
    events[WIFI_EVENT](NULL, WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED,
                       &(wifi_event_sta_disconnected_t){WIFI_REASON_AUTH_FAIL});
    associated_ap.primary = 0;
    assert(!group_radio_online(&profile));
    assert(group_radio_service(&g, 2100, &profile, false));
    assert(status.state == NET_BAD_PASSWORD && !*status.ip);
    assert(group_radio_service(&g, 2200, NULL, false));
}

static void rendezvous(void)
{
    tracker_group_t g = {.device = 12, .discovering = true};
    radio_plan_t p = {0};
    uint8_t frame[40] = {'M','G',GROUP_SETTINGS_VERSION,1,99};
    uint32_t ms = UINT32_MAX - 500;
    unsigned visited = 0;
    for (unsigned i = 0; i < 100; ++i, ms += 25) {
        radio_action_t a = radio_plan_step(&p, &g, ms, 1, 11, false);
        assert(a.pause_station && a.channel >= 1 && a.channel <= 11);
        if (a.probe) visited |= 1u << a.channel;
    }
    assert(visited == 0xffe);
    radio_plan_hear(&p, &g, ms, 11, frame, sizeof frame);
    frame[4] = 98;
    radio_plan_hear(&p, &g, ms, 2, frame, sizeof frame);
    g.discovering = false;
    g.saved.joining = 99;
    radio_action_t a = radio_plan_step(&p, &g, ms, 1, 11, false);
    assert(a.pause_station && a.channel == 11);
    g.saved.joining = 0;
    g.saved.id = 99;
    a = radio_plan_step(&p, &g, ms, 1, 11, false);
    assert(!a.pause_station && a.channel == 11);
    radio_plan_hear(&p, &g, ms, 11, (const uint8_t *)"MP\1", 3);
    assert(g.due && g.private_due);
    // A live split table periodically looks beyond its familiar peers.
    ms += 300000;
    frame[4] = 99;
    radio_plan_hear(&p, &g, ms, 11, frame, sizeof frame);
    a = radio_plan_step(&p, &g, ms, 1, 11, true);
    assert(!a.pause_station && a.channel == 11);
    for (unsigned i = 0; i < 30; ++i, ms += 40) {
        a = radio_plan_step(&p, &g, ms, 1, 11, false);
        if (a.probe && a.channel == 3) {
            radio_plan_hear(&p, &g, ms, 3, frame, sizeof frame);
            break;
        }
    }
    a = radio_plan_step(&p, &g, ms + 5000, 1, 11, false);
    assert(a.pause_station && a.channel == 3);
    a = radio_plan_step(&p, &g, ms + 8100, 1, 11, false);
    assert(!a.pause_station);
    ms += 300000;
    radio_plan_hear(&p, &g, ms, 3, frame, sizeof frame);
    a = radio_plan_step(&p, &g, ms, 1, 11, false);
    assert(a.pause_station && a.channel == 4);

    // Publishing after a verified move returns to the previous channel
    // promptly. A same-channel password correction keeps the station up.
    p = (radio_plan_t){.associated = true, .associated_channel = 3};
    radio_plan_hear(&p, &g, ms, 3, frame, sizeof frame);
    g.private_changed = true;
    a = radio_plan_step(&p, &g, ms, 1, 11, false);
    assert(!a.pause_station && !g.private_changed);
    p.associated_channel = 9;
    g.private_changed = true;
    a = radio_plan_step(&p, &g, ms+14000, 1, 11, false);
    assert(a.pause_station && a.channel == 3 && !g.private_changed && g.private_due);
    radio_plan_hear(&p, &g, ms+23000, 3, (const uint8_t *)"MP\1", 3);
    a = radio_plan_step(&p, &g, ms+23000, 1, 11, true);
    assert(a.defer_station && a.pause_station && a.channel == 3);
}

int main(void)
{
    dice_entropy_visit(true);
    assert(host_entropy_active && group_radio_device_id() == station);
    startup_failures();
    queue_handoff();
    shutdown_failures();
    suspend_during_scan();
    station_lifecycle();
    scan_results();
    hidden_station();
    rendezvous();
    assert(group_radio_set_active(false));
    assert(host_entropy_active);
    dice_entropy_visit(false);
    return 0;
}
