#include "group_radio.h"
#include "fw_peer.h"
#include "counter_transfer.h"
#include "radio_plan.h"
#include "dice_entropy.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
// The native driver test supplies the same calls before including this file.
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

static const char *TAG = "groups";
static const uint8_t broadcast[ESP_NOW_ETH_ALEN] = {255, 255, 255, 255, 255, 255};
enum { INITIAL_CHANNEL = 6, RX_DEPTH = 2 * GROUP_PEERS, RX_PER_TICK = GROUP_PEERS };
_Static_assert(GROUP_FRAME_MAX <= ESP_NOW_MAX_DATA_LEN, "Keep v1 ESP-NOW compatibility");
_Static_assert(ESP_NOW_MAX_TOTAL_PEER_NUM >= 1, "Need one broadcast slot");
_Static_assert(ESP_NOW_ETH_ALEN == 6, "Expected 48-bit station IDs");

typedef struct {
    uint64_t source;
    uint16_t size;
    uint8_t channel;
    uint8_t bytes[GROUP_FRAME_MAX];
} received_t;

// Keep the queue alive across radio restarts so a callback can never touch
// freed storage. Only the LVGL owner drains these bounded queues.
static StaticQueue_t queue_control;
// Only task-context code copies these payloads. Keep queue control blocks
// internal and leave scarce DMA memory available to Wi-Fi and the panel.
static EXT_RAM_BSS_ATTR uint8_t queue_data[RX_DEPTH * sizeof(received_t)];
static QueueHandle_t queue;
// Firmware blocks have their own bounded low-priority queue.
enum { BULK_DEPTH = 3 };
static StaticQueue_t bulk_control;
static EXT_RAM_BSS_ATTR uint8_t bulk_data[BULK_DEPTH * sizeof(received_t)];
static QueueHandle_t bulk;
// A scan, a provisioning burst or firmware traffic cannot take the last
// queue slots for counter handoffs. Drain those before other work.
enum { HANDOFF_DEPTH = GROUP_PEERS + 1 };
static StaticQueue_t handoff_control;
static EXT_RAM_BSS_ATTR uint8_t handoff_data[HANDOFF_DEPTH * sizeof(received_t)];
static QueueHandle_t handoff;
static atomic_uint dropped;
static radio_plan_t plan;
static uint32_t service_ms;
static esp_netif_t *station_netif;
static bool wifi_events, ip_events;
static atomic_int scan_result, disconnected;
static atomic_uint got_ip;
static atomic_bool linked;
static EXT_RAM_BSS_ATTR wifi_status_t status;
static wifi_profile_t active_profile;
static bool attempting, scanning, retrying, station_error;
static uint32_t attempted_at, scan_started, retry_started, polled_at;
static uint8_t first_channel = 1, last_channel = 11, tuned;

static void clear_secret(void *ptr, size_t size)
{
    volatile unsigned char *p = ptr;
    while (size--) *p++ = 0;
}

// Never forward driver log strings, configurations or raw station events.
// The service reads actual association and IP state before reporting either.
static void network_event(void *ctx, esp_event_base_t base, int32_t id, void *data)
{
    (void)ctx;
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_SCAN_DONE) {
            const wifi_event_sta_scan_done_t *event = data;
            // Encode success and the reported count together. Zero means pending.
            atomic_store(&scan_result, event->status ? -1 : 1 + (int)event->number);
        }
        if (id == WIFI_EVENT_STA_CONNECTED) {
            atomic_store(&got_ip, 0);
            atomic_store(&linked, true);
        }
        if (id == WIFI_EVENT_STA_DISCONNECTED) {
            atomic_store(&linked, false);
            atomic_store(&got_ip, 0);
            int reason = ((wifi_event_sta_disconnected_t *)data)->reason;
            // Our own leave notification may arrive after starting a new
            // attempt. Never classify it as a failure of that attempt.
            if (reason != WIFI_REASON_ASSOC_LEAVE && reason != WIFI_REASON_AUTH_LEAVE)
                atomic_store(&disconnected, 1 + reason);
        }
    } else if (base == IP_EVENT) {
        if (id == IP_EVENT_STA_LOST_IP) atomic_store(&got_ip, 0);
        if (id == IP_EVENT_STA_GOT_IP) {
            const ip_event_got_ip_t *event = data;
            if (event->esp_netif == station_netif && atomic_load(&linked))
                atomic_store(&got_ip, event->ip_info.ip.addr);
        }
    }
}

static esp_err_t setup_station(void)
{
    if (!station_netif) {
        // The IDF convenience constructor aborts on allocation failure.
        esp_netif_config_t config = ESP_NETIF_DEFAULT_WIFI_STA();
        esp_netif_t *netif = esp_netif_new(&config);
        if (!netif) return ESP_ERR_NO_MEM;
        esp_err_t err = esp_netif_attach_wifi_station(netif);
        if (err == ESP_OK) err = esp_wifi_set_default_wifi_sta_handlers();
        if (err != ESP_OK) {
            esp_netif_destroy_default_wifi(netif);
            return err;
        }
        station_netif = netif;
    }
    if (!wifi_events) {
        ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                           network_event, NULL), TAG, "Wi-Fi events");
        wifi_events = true;
    }
    if (!ip_events) {
        ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID,
                           network_event, NULL), TAG, "IP events");
        ip_events = true;
    }
    return ESP_OK;
}
static bool wifi_initialized, wifi_started, now_initialized, ready;
static int64_t retry_us;
// While changing drivers, the worker owns all station and driver state.
// Only LVGL touches the public status, entropy policy and group engine.
static bool changing;
static atomic_bool finished;
static bool requested_active, transition_ok;

static uint64_t device_id(const uint8_t *mac)
{
    uint64_t id = 0;
    for (unsigned i = 0; i < ESP_NOW_ETH_ALEN; ++i) id = (id << 8) | mac[i];
    return id;
}

uint64_t group_radio_device_id(void)
{
    uint8_t mac[ESP_NOW_ETH_ALEN];
    return esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK ? device_id(mac) : 0;
}

uint64_t group_radio_nonce(void)
{
    return dice_entropy_nonce();
}

static void receive(const esp_now_recv_info_t *info, const uint8_t *data, int size)
{
    if (!info || !info->src_addr || !data || size <= 0 || size > GROUP_FRAME_MAX) return;
    received_t event = {.source = device_id(info->src_addr), .size = (uint16_t)size};
    event.channel = info->rx_ctrl ? info->rx_ctrl->channel : 0;
    memcpy(event.bytes, data, size);
    QueueHandle_t target = group_frame_topic(data, size, FW_PEER_TOPIC) ? bulk : queue;
    if (group_frame_topic(data, size, TRANSFER_TOPIC)) target = handoff;
    if (xQueueSend(target, &event, 0) != pdTRUE)
        atomic_fetch_add_explicit(&dropped, 1, memory_order_relaxed);
}

static void group_radio_drain(tracker_group_t *group)
{
    if (!ready) return;
    received_t event;
    for (unsigned i = 0; i < RX_PER_TICK; ++i) {
        if (xQueueReceive(handoff, &event, 0) != pdTRUE &&
            xQueueReceive(queue, &event, 0) != pdTRUE &&
            xQueueReceive(bulk, &event, 0) != pdTRUE) break;
        if (group) radio_plan_hear(&plan, group, service_ms, event.channel, event.bytes, event.size);
        group_receive(group, event.source, event.bytes, event.size);
    }
}

bool group_radio_send(void *ctx, const uint8_t *data, size_t size)
{
    (void)ctx;
    // A transient search channel is not a place for joiners to wait.
    if (changing) return false;
    if (plan.sweep && plan.member && data && size >= GROUP_WIRE_HEADER &&
        !memcmp(data, "MG", 2) && data[2] == GROUP_SETTINGS_VERSION && data[3] == 1) return false;
    // A true result means queued locally. Periodic reconciliation repairs
    // loss, including dropped RX events. No per-recipient ACK is assumed.
    return ready && data && size && size <= GROUP_FRAME_MAX &&
           esp_now_send(broadcast, data, size) == ESP_OK;
}

static void log_resources(void)
{
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    ESP_LOGI(TAG, "internal free %u, largest %u, minimum %u, radio worker stack low %u",
             (unsigned)heap_caps_get_free_size(caps), (unsigned)heap_caps_get_largest_free_block(caps),
             (unsigned)heap_caps_get_minimum_free_size(caps), (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static esp_err_t start(void)
{
    if (!queue) {
        ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
        esp_err_t err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
        queue = xQueueCreateStatic(RX_DEPTH, sizeof(received_t), queue_data, &queue_control);
        bulk = xQueueCreateStatic(BULK_DEPTH, sizeof(received_t), bulk_data, &bulk_control);
        handoff = xQueueCreateStatic(HANDOFF_DEPTH, sizeof(received_t), handoff_data, &handoff_control);
        if (!queue || !bulk || !handoff) return ESP_ERR_NO_MEM;
    }
    // Driver verbosity can expose network configuration during failures.
    esp_log_level_set("wifi", ESP_LOG_NONE);
    esp_log_level_set("wpa", ESP_LOG_NONE);
    esp_log_level_set("WIFI", ESP_LOG_NONE);
    esp_log_level_set("esp_netif_handlers", ESP_LOG_WARN); // Suppress local addresses.
    ESP_RETURN_ON_ERROR(setup_station(), TAG, "station interface");
    xQueueReset(handoff);
    xQueueReset(queue);
    xQueueReset(bulk);
    atomic_store_explicit(&dropped, 0, memory_order_relaxed);
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    config.nvs_enable = false;
    // Only small connectionless frames. Leave internal RAM for panel DMA.
    config.static_rx_buf_num = 6;
    config.dynamic_rx_buf_num = 12;
    config.dynamic_tx_buf_num = 8;
    ESP_RETURN_ON_ERROR(esp_wifi_init(&config), TAG, "Wi-Fi init");
    wifi_initialized = true;
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "RAM config");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "station mode");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Wi-Fi start");
    wifi_started = true;
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_NONE), TAG, "continuous reception");
    ESP_RETURN_ON_ERROR(esp_wifi_set_channel(INITIAL_CHANNEL, WIFI_SECOND_CHAN_NONE), TAG, "channel");
    tuned = INITIAL_CHANNEL;
    wifi_country_t country;
    ESP_RETURN_ON_ERROR(esp_wifi_get_country(&country), TAG, "channel range");
    first_channel = country.schan;
    last_channel = country.schan + country.nchan - 1;
    ESP_RETURN_ON_ERROR(esp_now_init(), TAG, "ESP-NOW init");
    now_initialized = true;

    // Group ID and logical destinations travel in the envelope. All seven
    // remote members share one unencrypted broadcast entry in the IDF table.
    // Channel zero always follows the shared station, including AP moves.
    esp_now_peer_info_t peer = {.channel = 0, .ifidx = WIFI_IF_STA};
    memcpy(peer.peer_addr, broadcast, sizeof(broadcast));
    ESP_RETURN_ON_ERROR(esp_now_add_peer(&peer), TAG, "broadcast peer");
    ESP_RETURN_ON_ERROR(esp_now_register_recv_cb(receive), TAG, "receive callback");
    ready = true;
    ESP_LOGI(TAG, "channel %d, broadcast registered, RX %u bytes", tuned,
             (unsigned)(sizeof(queue_data) + sizeof(queue_control) + sizeof(bulk_data) + sizeof(bulk_control) +
                        sizeof(handoff_data) + sizeof(handoff_control)));
    // IDF documents the broadcast registration requirement, but does not
    // promise how multicast addresses count in this diagnostic.
    esp_now_peer_num_t peers;
    if (esp_now_get_peer_num(&peers) == ESP_OK)
        ESP_LOGI(TAG, "driver reports %d/%d peers (%d encrypted)",
                 peers.total_num, ESP_NOW_MAX_TOTAL_PEER_NUM, peers.encrypt_num);
    log_resources();
    return ESP_OK;
}

static esp_err_t stop(void)
{
    if (ready) log_resources(); // Includes the session before driver memory is freed.
    ready = false;
    attempting = retrying = scanning = station_error = false;
    clear_secret(&active_profile, sizeof(active_profile));
    memset(&plan, 0, sizeof(plan));
    if (now_initialized) {
        ESP_RETURN_ON_ERROR(esp_now_deinit(), TAG, "ESP-NOW shutdown");
        now_initialized = false;
        ESP_LOGI(TAG, "stopped, RX queue drops %u", atomic_load_explicit(&dropped, memory_order_relaxed));
    }
    if (wifi_started) {
        ESP_RETURN_ON_ERROR(esp_wifi_stop(), TAG, "Wi-Fi stop");
        wifi_started = false;
    }
    if (wifi_initialized) {
        ESP_RETURN_ON_ERROR(esp_wifi_deinit(), TAG, "Wi-Fi shutdown");
        wifi_initialized = false;
    }
    return ESP_OK;
}

static void change_driver(void *unused)
{
    (void)unused;
    esp_err_t err = wifi_initialized ? stop() : ESP_OK;
    if (err == ESP_OK && requested_active) {
        err = start();
        if (err != ESP_OK) stop();
    }
    transition_ok = err == ESP_OK;
    atomic_store(&finished, true);
#ifdef ESP_PLATFORM
    vTaskDelete(NULL);
#endif
}

static bool collect_driver(void)
{
    if (!atomic_load(&finished)) return false;
    changing = false;
    // Partial cleanup can retain ADC ownership without providing RF entropy.
    dice_entropy_radio(ready ? RADIO_ON : wifi_initialized ? RADIO_TRANSITION : RADIO_OFF);
    retry_us = transition_ok ? 0 : esp_timer_get_time() + 5000000;
    return transition_ok;
}

static bool group_radio_set_active(bool active)
{
    if (changing && !collect_driver()) return false;
    if (ready && active) return true;
    if (!active && !wifi_initialized) {
        retry_us = 0;
        return true;
    }
    if (esp_timer_get_time() < retry_us) return false;
    changing = true;
    requested_active = active;
    atomic_store(&finished, false);
    dice_entropy_radio(RADIO_TRANSITION);
#ifdef ESP_PLATFORM
    if (xTaskCreate(change_driver, "radio", 5120, NULL, 2, NULL) == pdPASS) return false;
    transition_ok = false;
    atomic_store(&finished, true);
#else
    change_driver(NULL);
#endif
    return collect_driver();
}

bool group_radio_transitioning(void) { return changing; }

const wifi_status_t *group_radio_status(void) { return &status; }

bool group_radio_online(const wifi_profile_t *profile)
{
    return !changing && profile && ready && attempting && status.state == NET_ONLINE &&
           atomic_load(&linked) && atomic_load(&got_ip) && !atomic_load(&disconnected) &&
           !memcmp(profile, &active_profile, sizeof(active_profile));
}

static void report(network_state_t state, uint8_t channel, uint32_t address)
{
    char ip[sizeof(status.ip)] = {0};
    if (address) {
        const uint8_t *b = (const uint8_t *)&address;
        snprintf(ip, sizeof(ip), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    }
    if (status.state == state && status.channel == channel && !strcmp(ip, status.ip)) return;
    if (state == NET_ONLINE)
        ESP_LOGI(TAG, "station associated, DHCP event and interface address match");
    else if (state == NET_ASSOCIATED)
        ESP_LOGI(TAG, "station associated, waiting for DHCP");
    status.state = state;
    status.channel = channel;
    memcpy(status.ip, ip, sizeof(ip));
    ++status.generation;
}

bool group_radio_suspend(bool *failed)
{
    // Drop queued scans too. The next start resets the driver queues, channel
    // plan and RAM profile. No network or membership record changes here.
    if (status.scanning || status.count || status.scan_error || status.state != NET_OFF) {
        status = (wifi_status_t){.generation = status.generation + 1};
    }
    bool stopped = group_radio_set_active(false);
    *failed = !stopped && !changing;
    return stopped;
}

bool group_radio_scan(void)
{
    if (status.scanning) return true;
    status.scanning = true;
    status.scan_error = false;
    status.count = 0;
    status.unnamed_count = status.outside_count = status.unsupported_count = 0;
    ++status.generation;
    return true;
}

static bool personal(int auth)
{
    return auth == WIFI_AUTH_WPA2_PSK || auth == WIFI_AUTH_WPA_WPA2_PSK ||
           auth == WIFI_AUTH_WPA2_WPA3_PSK || auth == WIFI_AUTH_WPA3_PSK;
}

// Read the completed list in RSSI order. The old one-at-a-time loop treated
// every driver read error as end-of-list, including a failure on record one.
static bool read_scan(unsigned reported)
{
    uint16_t count = 0;
    esp_err_t err = esp_wifi_scan_get_ap_num(&count);
    uint16_t read = count;
    wifi_ap_record_t *records = NULL;
    if (err == ESP_OK && count) {
        // Keep the potentially large list off the UI stack. Filter before
        // limiting the picker so a busy venue cannot hide all supported APs.
        records = calloc(count, sizeof(*records));
        err = records ? esp_wifi_scan_get_ap_records(&read, records) : ESP_ERR_NO_MEM;
    }
    if (err != ESP_OK || read != count || (!count && reported)) {
        ESP_LOGW(TAG, "scan read failed event=%u total=%u read=%u error=%d",
                 reported, (unsigned)count, (unsigned)read, (int)err);
        free(records);
        return false;
    }
    for (unsigned i = 0; i < count && status.count < MTG_AP_MAX; ++i) {
        const wifi_ap_record_t *ap = &records[i];
        if (!ap->ssid[0]) { ++status.unnamed_count; continue; }
        if (ap->primary < first_channel || ap->primary > last_channel) { ++status.outside_count; continue; }
        if (ap->authmode != WIFI_AUTH_OPEN && !personal(ap->authmode)) { ++status.unsupported_count; continue; }
        wifi_network_t *net = &status.aps[status.count++];
        *net = (wifi_network_t){.channel = ap->primary, .open = ap->authmode == WIFI_AUTH_OPEN};
        memcpy(net->ssid, ap->ssid, sizeof(net->ssid)-1);
        memcpy(net->bssid, ap->bssid, sizeof(net->bssid));
    }
    free(records);
    ESP_LOGI(TAG, "scan event=%u total=%u shown=%u skipped unnamed=%u channel=%u security=%u",
             reported, (unsigned)count, status.count, status.unnamed_count,
             status.outside_count, status.unsupported_count);
    return true;
}

static void finish_scan(int result)
{
    bool success = result > 0 && read_scan((unsigned)(result - 1));
    // Bulk retrieval frees the list. Also clear after cancellation, failure
    // or an empty scan, where no bulk call necessarily ran.
    if (scanning && (!success || !status.count)) esp_wifi_clear_ap_list();
    if (!success) ESP_LOGW(TAG, "scan failed or interrupted");
    scanning = status.scanning = false;
    status.scan_error = !success;
    ++status.generation;
}

static network_state_t failure_state(int reason)
{
    switch (reason) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT: return NET_BAD_PASSWORD;
    case WIFI_REASON_NO_AP_FOUND: return NET_NOT_FOUND;
    default: return NET_ERROR;
    }
}

static void disconnect_station(void)
{
    if (attempting) {
        esp_err_t err = esp_wifi_disconnect();
        if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_CONNECT) station_error = true;
    }
    attempting = false;
    tuned = 0;
    atomic_store(&got_ip, 0);
    // Leave no previous credentials in the RAM-only station configuration.
    wifi_config_t blank = {0};
    if (esp_wifi_set_config(WIFI_IF_STA, &blank) != ESP_OK) station_error = true;
}

static void failed(uint32_t now, network_state_t state)
{
    disconnect_station();
    retrying = true;
    retry_started = now;
    report(state, 0, 0);
}

static void associate(uint32_t now)
{
    const wifi_network_t *net = &active_profile.network;
    wifi_config_t config = {0};
    memcpy(config.sta.ssid, net->ssid, sizeof(config.sta.ssid));
    memcpy(config.sta.password, active_profile.password, sizeof(config.sta.password));
    // Scanned selections follow one AP across channel changes. A manually
    // entered hidden network has no known AP, so search by exact SSID.
    config.sta.bssid_set = !net->hidden;
    if (!net->hidden) memcpy(config.sta.bssid, net->bssid, sizeof(config.sta.bssid));
    config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    config.sta.threshold.authmode = net->open ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    config.sta.pmf_cfg.capable = true;
    config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    atomic_store(&disconnected, 0);
    atomic_store(&linked, false);
    atomic_store(&got_ip, 0);
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &config);
    clear_secret(&config, sizeof(config));
    if (err == ESP_OK) err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "station start error=%d", (int)err);
        failed(now, NET_ERROR);
        return;
    }
    attempting = true;
    retrying = false;
    attempted_at = polled_at = now;
    report(NET_CONNECTING, 0, 0);
}

static bool selected_ap(const wifi_ap_record_t *ap)
{
    const wifi_network_t *net = &active_profile.network;
    if (strncmp((const char *)ap->ssid, net->ssid, sizeof(net->ssid))) return false;
    if (net->open ? ap->authmode != WIFI_AUTH_OPEN : !personal(ap->authmode)) return false;
    return net->hidden || !memcmp(ap->bssid, net->bssid, sizeof(ap->bssid));
}

static void poll_station(uint32_t now)
{
    if (!attempting) return;
    int reason = atomic_exchange(&disconnected, 0);
    if (!reason && now - polled_at < 300) return;
    polled_at = now;
    wifi_ap_record_t ap;
    esp_err_t err = esp_wifi_sta_get_ap_info(&ap);
    if (err != ESP_OK || !selected_ap(&ap)) {
        if (reason || status.state != NET_CONNECTING || now - attempted_at >= 15000) {
            ESP_LOGW(TAG, "station unavailable reason=%d query=%d profile_mismatch=%d",
                     reason ? reason-1 : 0, (int)err, err == ESP_OK);
            failed(now, failure_state(reason-1));
        }
        return;
    }
    esp_netif_ip_info_t ip;
    uint32_t lease = atomic_load(&got_ip);
    if (lease && esp_netif_get_ip_info(station_netif, &ip) == ESP_OK && ip.ip.addr == lease) {
        report(NET_ONLINE, ap.primary, lease);
        attempted_at = now;
    } else if (now - attempted_at >= 45000) {
        ESP_LOGW(TAG, "station address timeout");
        failed(now, NET_ERROR);
    } else {
        report(NET_ASSOCIATED, ap.primary, 0);
    }
}

bool group_radio_service(tracker_group_t *group, uint32_t now,
                         const wifi_profile_t *profile, bool busy)
{
    bool active = group_active(group) || profile || status.scanning;
    if (!group_radio_set_active(active)) {
        if (changing) return true; // Boot and scans can wait without reporting failure.
        if (status.scanning) finish_scan(0);
        report(profile ? NET_ERROR : NET_OFF, 0, 0);
        return false;
    }
    if (!active) {
        report(NET_OFF, 0, 0);
        return true;
    }
    service_ms = now;
    group_radio_drain(group);
    // A received update may have cleared the borrowed selection. The next
    // tick will resolve the new source through device_settings.
    if (profile && !profile->network.ssid[0]) profile = NULL;
    bool changed = profile ? memcmp(profile, &active_profile, sizeof(active_profile)) != 0 :
                             active_profile.network.ssid[0] != 0;

    if (scanning) {
        int result = atomic_exchange(&scan_result, 0);
        if (!result && !busy && !changed && now - scan_started < 12000) return true;
        if (!result && esp_wifi_scan_stop() != ESP_OK) station_error = true;
        finish_scan(result);
        tuned = 0;
    }
    poll_station(now);
    if (station_error) goto reset;
    if (status.scanning && !changed && !busy && (!attempting || status.state != NET_CONNECTING)) {
        atomic_store(&scan_result, 0);
        // Allow more than two typical beacon intervals across every permitted
        // channel. Count unnamed radios for diagnostics, never offer blank rows.
        wifi_scan_config_t scan = {
            .scan_type = WIFI_SCAN_TYPE_ACTIVE, .show_hidden = true,
            .scan_time.active.max = 240,
        };
        ESP_LOGI(TAG, "scan starting, allowed channels %u-%u", (unsigned)first_channel, (unsigned)last_channel);
        esp_err_t err = esp_wifi_scan_start(&scan, false);
        if (err == ESP_OK) {
            scanning = true;
            scan_started = now;
            return true;
        }
        ESP_LOGW(TAG, "scan start error=%d", (int)err);
        finish_scan(0);
    }

    plan.associated = status.state == NET_ASSOCIATED || status.state == NET_ONLINE;
    plan.associated_channel = status.channel;
    radio_action_t action = radio_plan_step(&plan, group, now, first_channel, last_channel, busy);
    if (changed) {
        if (profile && action.defer_station && attempting) return true;
        if (active_profile.network.ssid[0]) disconnect_station();
        clear_secret(&active_profile, sizeof(active_profile));
        if (profile) active_profile = *profile;
        retrying = false;
        report(profile ? NET_CONNECTING : NET_OFF, 0, 0);
    }

    if (action.pause_station && attempting) {
        disconnect_station();
        report(NET_CONNECTING, 0, 0);
    }
    if (station_error) goto reset;
    if (!action.pause_station && !action.defer_station && profile && !attempting &&
        (!retrying || now - retry_started >= 20000)) associate(now);
    if (station_error) goto reset;
    if (attempting) return true; // No retunes while the station owns the channel.
    if (tuned != action.channel) {
        if (esp_wifi_set_channel(action.channel, WIFI_SECOND_CHAN_NONE) != ESP_OK) return false;
        tuned = action.channel;
    }
    if (action.probe) group_radio_send(NULL, (const uint8_t *)"MP\1", 3);
    return true;

reset:
    // Never retune on uncertain station ownership or retain a configuration
    // the driver would not clear. The normal startup path can recover.
    group_radio_set_active(false);
    report(profile ? NET_ERROR : NET_OFF, 0, 0);
    return false;
}
