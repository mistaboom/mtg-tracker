#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { MTG_AP_MAX = 16 };
typedef struct {
    char ssid[33];
    uint8_t bssid[6], channel;
    bool open;
    bool hidden; // Manual Personal network. Exact SSID, zero channel and BSSID.
} wifi_network_t;
typedef struct {
    wifi_network_t network;
    char password[65];
} wifi_profile_t;
typedef enum {
    NET_OFF, NET_CONNECTING, NET_ASSOCIATED, NET_ONLINE, NET_BAD_PASSWORD,
    NET_NOT_FOUND, NET_ERROR
} network_state_t;
typedef struct {
    network_state_t state;
    char ip[16];
    uint8_t channel;
    bool scanning, scan_error;
    unsigned count;
    // Exclusions before the picker filled, counted once per AP in this order.
    unsigned unnamed_count, outside_count, unsupported_count;
    wifi_network_t aps[MTG_AP_MAX];
    uint32_t generation;
} wifi_status_t;

typedef enum { PAIR_NONE, PAIR_WAIT, PAIR_COMPARE, PAIR_REQUEST, PAIR_DENIED, PAIR_FAILED,
               PAIR_LEGACY, PAIR_TRUSTED } pair_state_t;
typedef struct {
    pair_state_t state;
    uint64_t peer;
    char code[24];
    uint32_t generation;
} pair_status_t;
