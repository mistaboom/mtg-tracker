#pragma once

#include "pair_link.h"
#include "tracker_group.h"

// Local credentials survive Forget. Only the authenticated copy and its
// revision travel between members. A pending local edit must get an IP first.
typedef struct {
    wifi_profile_t local, shared;
    uint8_t key[32];
    uint64_t revision, writer;
    bool disabled, pending, forgotten;
} wifi_saved_t;

enum { WIFI_STORE_MAX = GROUP_STORE_MAX + 4 + PAIR_GIFT_SIZE + 2 * 106 };

// Optional edit-clock calibration. These callbacks never set system/TLS time.
typedef struct {
    void *ctx;
    uint32_t (*now)(void *ctx); // Fresh monotonic reading for RTT when receive can precede tick.
    uint64_t (*read)(void *ctx, uint64_t group, uint64_t *until);
    void (*sample)(void *ctx, uint64_t group, uint64_t time, uint64_t until);
    uint8_t challenge[12];
    uint64_t group;
    uint32_t sent, delay;
    unsigned peers;
    bool outstanding;
} wifi_clock_t;

typedef struct {
    tracker_group_t *group;
    wifi_clock_t clock;
    wifi_saved_t saved;
    const wifi_saved_t *edit;
    pair_link_t link;
    bool (*random)(void *, uint8_t *, size_t);
    uint32_t last_tx, last_save;
    bool retry_save;
} wifi_sync_t;

// Use a zero-initialized instance. Reset before discarding or reloading.
void wifi_sync_reset(wifi_sync_t *w);
bool wifi_sync_init(wifi_sync_t *w, tracker_group_t *g, uint64_t device, group_io_t io,
                    bool (*random)(void *, uint8_t *, size_t),
                    const uint8_t *legacy, const uint8_t *blob, size_t len);
const wifi_profile_t *wifi_selected(const wifi_sync_t *w);
bool wifi_edit(wifi_sync_t *w, const wifi_network_t *network, const char *password);
// Forget both saved profiles locally. A newer group network can still arrive.
bool wifi_forget_networks(wifi_sync_t *w);
bool wifi_enable(wifi_sync_t *w, bool enable);
bool wifi_decide(wifi_sync_t *w, uint32_t generation, const char *digits);
// online is true only for an IP on the current selection. Run after transfers.
void wifi_sync_tick(wifi_sync_t *w, uint32_t now, bool online, bool busy);

// First unused relative coordinate above all retained per-key floors.
uint64_t wifi_relative_origin(const tracker_group_t *group);

// Authenticate a domain-separated frame together with its transport source.
bool wifi_auth_tag(const wifi_sync_t *w, uint64_t source, const uint8_t *frame,
                   size_t len, uint8_t tag[GROUP_TAG_SIZE]);
