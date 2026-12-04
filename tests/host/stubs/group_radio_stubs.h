#pragma once

// Only the IDF calls exercised by group_radio.c. The simulated network and
// settings convergence tests live separately in group_sim and test_groups.
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include "bootloader_random.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_WIFI_NOT_CONNECT 0x300f
#define ESP_RETURN_ON_ERROR(call, ...) do { \
    esp_err_t result = (call); \
    if (result != ESP_OK) return result; \
} while (0)
#define ESP_NOW_ETH_ALEN 6
#define ESP_NOW_MAX_DATA_LEN 250
#define ESP_NOW_MAX_TOTAL_PEER_NUM 20
#define WIFI_INIT_CONFIG_DEFAULT() {0}
enum { ESP_MAC_WIFI_STA, WIFI_STORAGE_RAM, WIFI_MODE_STA, WIFI_PS_NONE, WIFI_SECOND_CHAN_NONE, WIFI_IF_STA };
typedef struct { uint8_t channel; } wifi_pkt_rx_ctrl_t;
typedef struct { uint8_t *src_addr; wifi_pkt_rx_ctrl_t *rx_ctrl; } esp_now_recv_info_t;
typedef struct { int nvs_enable, static_rx_buf_num, dynamic_rx_buf_num, dynamic_tx_buf_num; } wifi_init_config_t;
typedef struct { uint8_t peer_addr[6]; int channel, ifidx; bool encrypt; } esp_now_peer_info_t;
typedef struct { int total_num, encrypt_num; } esp_now_peer_num_t;
#define heap_caps_get_free_size(caps) ((void)(caps), 0)
#define heap_caps_get_largest_free_block(caps) ((void)(caps), 0)
#define heap_caps_get_minimum_free_size(caps) ((void)(caps), 0)
#define uxTaskGetStackHighWaterMark(task) 0

// Model FreeRTOS by-value copies in the actual buffer supplied by the board.
typedef struct { uint8_t *data; size_t depth, size, used; } StaticQueue_t;
typedef StaticQueue_t *QueueHandle_t;
static QueueHandle_t xQueueCreateStatic(unsigned depth, size_t size, uint8_t *data, QueueHandle_t q)
{
    *q = (StaticQueue_t){data, depth, size, 0};
    return q;
}

static void xQueueReset(QueueHandle_t q) { q->used = 0; }

static int xQueueSend(QueueHandle_t q, const void *item, int wait)
{
    assert(!wait);
    if (q->used == q->depth) return 0;
    memcpy(q->data + q->used++ * q->size, item, q->size);
    return pdTRUE;
}

static int xQueueReceive(QueueHandle_t q, void *item, int wait)
{
    assert(!wait);
    if (!q->used) return 0;
    memcpy(item, q->data, q->size);
    memmove(q->data, q->data + q->size, --q->used * q->size);
    return pdTRUE;
}

enum failure {
    NONE, NETIF, LOOP, INIT, STORAGE, MODE, START, POWER, SET_CHANNEL, NOW_INIT,
    ADD_PEER, REGISTER, COUNT_PEERS, SEND, NOW_STOP, STOP, DEINIT, CLEAR_CONFIG, SCAN_COUNT, SCAN_READ, SCAN_SHORT
};
static enum failure fault;
static bool driver, rf, espnow, connecting, scan_in_progress;
static uint8_t current_channel;
static int reported_peers;
static uint8_t mac[6] = {0, 1, 2, 3, 4, 5};
static const uint8_t all[6] = {255, 255, 255, 255, 255, 255};
static void (*rx)(const esp_now_recv_info_t *, const uint8_t *, int);

static esp_err_t esp_read_mac(uint8_t *out, int kind)
{
    assert(kind == ESP_MAC_WIFI_STA);
    memcpy(out, mac, sizeof(mac));
    return ESP_OK;
}

static esp_err_t esp_netif_init(void) { return fault == NETIF ? ESP_FAIL : ESP_OK; }
static esp_err_t esp_event_loop_create_default(void) { return fault == LOOP ? ESP_FAIL : ESP_OK; }
static esp_err_t esp_wifi_init(wifi_init_config_t *cfg)
{
    assert(!host_entropy_active && !driver && !cfg->nvs_enable);
    if (fault == INIT) return ESP_FAIL;
    driver = true;
    return ESP_OK;
}

static esp_err_t esp_wifi_set_storage(int mode)
{
    assert(driver && mode == WIFI_STORAGE_RAM);
    return fault == STORAGE ? ESP_FAIL : ESP_OK;
}

static esp_err_t esp_wifi_set_mode(int mode)
{
    assert(driver && mode == WIFI_MODE_STA);
    return fault == MODE ? ESP_FAIL : ESP_OK;
}

static esp_err_t esp_wifi_start(void)
{
    assert(driver && !rf);
    if (fault == START) return ESP_FAIL;
    rf = true;
    return ESP_OK;
}

static esp_err_t esp_wifi_set_ps(int mode)
{
    assert(rf && mode == WIFI_PS_NONE);
    return fault == POWER ? ESP_FAIL : ESP_OK;
}

static esp_err_t esp_wifi_set_channel(int channel, int second)
{
    assert(rf && !connecting && !scan_in_progress && channel >= 1 && channel <= 11 &&
           second == WIFI_SECOND_CHAN_NONE);
    current_channel = channel;
    return fault == SET_CHANNEL ? ESP_FAIL : ESP_OK;
}

static esp_err_t esp_now_init(void)
{
    assert(rf && !espnow);
    if (fault == NOW_INIT) return ESP_FAIL;
    espnow = true;
    return ESP_OK;
}

static esp_err_t esp_now_add_peer(const esp_now_peer_info_t *p)
{
    assert(espnow && !memcmp(p->peer_addr, all, 6) && !p->encrypt);
    assert(p->channel == 0 && p->ifidx == WIFI_IF_STA);
    return fault == ADD_PEER ? ESP_FAIL : ESP_OK;
}

static esp_err_t esp_now_get_peer_num(esp_now_peer_num_t *n)
{
    *n = (esp_now_peer_num_t){reported_peers, 0};
    return fault == COUNT_PEERS ? ESP_FAIL : ESP_OK;
}

static esp_err_t esp_now_register_recv_cb(void (*callback)(const esp_now_recv_info_t *, const uint8_t *, int))
{
    assert(espnow);
    if (fault == REGISTER) return ESP_FAIL;
    rx = callback;
    return ESP_OK;
}

static esp_err_t esp_now_send(const uint8_t *dest, const uint8_t *data, size_t size)
{
    assert(espnow && !memcmp(dest, all, 6) && data && size && size <= ESP_NOW_MAX_DATA_LEN);
    return fault == SEND ? ESP_FAIL : ESP_OK;
}

static esp_err_t esp_now_deinit(void)
{
    assert(espnow);
    if (fault == NOW_STOP) return ESP_FAIL;
    espnow = false;
    rx = NULL;
    return ESP_OK;
}

static esp_err_t esp_wifi_stop(void)
{
    assert(rf && !espnow);
    if (fault == STOP) return ESP_FAIL;
    connecting = scan_in_progress = false;
    rf = false;
    return ESP_OK;
}

static esp_err_t esp_wifi_deinit(void)
{
    assert(driver && !rf);
    if (fault == DEINIT) return ESP_FAIL;
    driver = false;
    return ESP_OK;
}

#define ESP_LOG_NONE 0
#define esp_log_level_set(tag, level) ((void)0)
typedef int esp_event_base_t;
enum { WIFI_EVENT = 1, IP_EVENT, ESP_EVENT_ANY_ID, WIFI_EVENT_SCAN_DONE,
       WIFI_EVENT_STA_CONNECTED, WIFI_EVENT_STA_DISCONNECTED, IP_EVENT_STA_GOT_IP, IP_EVENT_STA_LOST_IP };
enum { WIFI_AUTH_OPEN, WIFI_AUTH_WEP, WIFI_AUTH_WPA2_PSK, WIFI_AUTH_WPA_WPA2_PSK,
       WIFI_AUTH_WPA2_WPA3_PSK, WIFI_AUTH_WPA3_PSK, WIFI_ALL_CHANNEL_SCAN, WPA3_SAE_PWE_BOTH };
enum { WIFI_REASON_ASSOC_LEAVE = 8, WIFI_REASON_AUTH_LEAVE = 3, WIFI_REASON_AUTH_FAIL = 202, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT = 15,
       WIFI_REASON_HANDSHAKE_TIMEOUT = 204, WIFI_REASON_NO_AP_FOUND = 201 };
typedef int esp_netif_t;
typedef int esp_netif_config_t;
#define ESP_NETIF_DEFAULT_WIFI_STA() 1
typedef struct { struct { uint32_t addr; } ip; } esp_netif_ip_info_t;
typedef struct { esp_netif_t *esp_netif; esp_netif_ip_info_t ip_info; } ip_event_got_ip_t;
typedef struct { int status; uint8_t number; } wifi_event_sta_scan_done_t;
enum { WIFI_SCAN_TYPE_ACTIVE };
typedef struct {
    uint8_t *ssid, *bssid, channel;
    int scan_type;
    bool show_hidden;
    struct { struct { unsigned min, max; } active; } scan_time;
} wifi_scan_config_t;
typedef struct { int reason; } wifi_event_sta_disconnected_t;
typedef struct { uint8_t schan, nchan; } wifi_country_t;
typedef struct { uint8_t ssid[33], bssid[6], primary; int authmode; } wifi_ap_record_t;
typedef struct {
    struct {
        uint8_t ssid[32], password[64], bssid[6];
        bool bssid_set;
        int scan_method, sae_pwe_h2e;
        struct { int authmode; } threshold;
        struct { bool capable; } pmf_cfg;
    } sta;
} wifi_config_t;
static esp_netif_t interface;
static esp_netif_ip_info_t lease;
static wifi_config_t configured;
static wifi_ap_record_t available[32], associated_ap;
static unsigned found, attempts;
typedef void (*event_fn)(void *, esp_event_base_t, int32_t, void *);
static event_fn events[3];

static esp_netif_t *esp_netif_new(esp_netif_config_t *cfg) { assert(*cfg); return &interface; }
static int esp_netif_attach_wifi_station(esp_netif_t *n) { assert(n == &interface); return ESP_OK; }
static int esp_wifi_set_default_wifi_sta_handlers(void) { return ESP_OK; }
static void esp_netif_destroy_default_wifi(esp_netif_t *n) { assert(n == &interface); }
static int esp_event_handler_register(int base, int id, event_fn cb, void *ctx)
{
    assert(!events[base] && id == ESP_EVENT_ANY_ID && !ctx);
    events[base] = cb;
    return ESP_OK;
}
static int esp_wifi_get_country(wifi_country_t *out)
{
    *out = (wifi_country_t){1,11};
    return ESP_OK;
}
static int esp_wifi_scan_start(const wifi_scan_config_t *cfg, bool block)
{
    assert(rf && cfg && !block && !scan_in_progress);
    assert(!cfg->ssid && !cfg->bssid && !cfg->channel && cfg->show_hidden);
    assert(cfg->scan_type == WIFI_SCAN_TYPE_ACTIVE && cfg->scan_time.active.max >= 200);
    scan_in_progress = true;
    return ESP_OK;
}
static int esp_wifi_scan_stop(void) { scan_in_progress = false; return ESP_OK; }
static int esp_wifi_scan_get_ap_num(uint16_t *num)
{
    assert(!scan_in_progress);
    if (fault == SCAN_COUNT) return ESP_FAIL;
    *num = found;
    return ESP_OK;
}
static int esp_wifi_scan_get_ap_records(uint16_t *num, wifi_ap_record_t *aps)
{
    assert(!scan_in_progress && *num == found && found);
    if (fault == SCAN_READ) return ESP_FAIL;
    if (fault == SCAN_SHORT) --*num;
    memcpy(aps, available, *num * sizeof(*aps));
    found = 0;
    return ESP_OK;
}
static int esp_wifi_clear_ap_list(void) { found = 0; return ESP_OK; }
static int esp_wifi_set_config(int ifx, const wifi_config_t *cfg)
{
    assert(rf && !scan_in_progress && !connecting && ifx == WIFI_IF_STA);
    if (fault == CLEAR_CONFIG && !cfg->sta.ssid[0]) return ESP_FAIL;
    configured = *cfg;
    return ESP_OK;
}
static int esp_wifi_connect(void)
{
    assert(rf && !scan_in_progress && !connecting && configured.sta.ssid[0]);
    connecting = true;
    ++attempts;
    return ESP_OK;
}
static int esp_wifi_disconnect(void)
{
    connecting = false;
    associated_ap.primary = 0;
    return ESP_OK;
}
static int esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap)
{
    *ap = associated_ap;
    return connecting && ap->primary ? ESP_OK : ESP_FAIL;
}
static int esp_netif_get_ip_info(esp_netif_t *n, esp_netif_ip_info_t *info)
{
    assert(n == &interface);
    *info = lease;
    return ESP_OK;
}
