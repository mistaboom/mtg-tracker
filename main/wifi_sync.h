#pragma once

#include "pair_link.h"
#include "tracker_group.h"

// Local credentials survive Forget. Only the authenticated copy and its
// revision travel between members. A pending local edit must get an IP first.
typedef struct {
    wifi_profile_t local, shared;
    uint8_t key[32];
    uint64_t revision, writer;
    bool disabled, pending;
} wifi_saved_t;

enum { WIFI_STORE_MAX = GROUP_STORE_MAX + 4 + PAIR_GIFT_SIZE + 2 * 106 };

typedef struct {
    tracker_group_t *group;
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
                    const uint8_t *legacy, const bool *known, const uint8_t *blob, size_t len);
const wifi_profile_t *wifi_selected(const wifi_sync_t *w);
bool wifi_edit(wifi_sync_t *w, const wifi_network_t *network, const char *password);
bool wifi_enable(wifi_sync_t *w, bool enable);
bool wifi_decide(wifi_sync_t *w, uint32_t generation, const char *digits);
// online is true only for an IP on the current selection. Run after transfers.
void wifi_sync_tick(wifi_sync_t *w, uint32_t now, bool online, bool busy);
