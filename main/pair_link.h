#pragma once

#include "wifi_types.h"
#include <stddef.h>

enum { PAIR_GIFT_SIZE = 48 };

typedef struct {
    void *ctx;
    bool (*random)(void *ctx, uint8_t *bytes, size_t len);
    bool (*send)(void *ctx, const uint8_t *bytes, size_t len);
    bool (*adopt)(void *ctx, const uint8_t gift[PAIR_GIFT_SIZE]);
} pair_io_t;

// Zero initialize. Call all APIs from one task. Call reset before dropping
// or changing a membership, including Forget. IO callbacks run on that task.
typedef struct {
    pair_status_t status;
    pair_io_t io;
    uint64_t device, group, attempt, denied_peer;
    uint32_t now, started, last_tx, last_seen;
    bool host, started_tx;
    struct pair_session *session;
} pair_link_t;

void pair_link_reset(pair_link_t *p);
// Call once per Join (also on reboot while pending), with radio entropy ready.
bool pair_link_join(pair_link_t *p, pair_io_t io, uint64_t device, uint64_t group, uint32_t now);
// Call once per trusted membership, including on reboot.
void pair_link_host(pair_link_t *p, pair_io_t io, uint64_t device, uint64_t group);
// digits NULL denies. Supply the current gift on approval.
bool pair_link_decide(pair_link_t *p, uint32_t generation, const char *digits,
                      const uint8_t gift[PAIR_GIFT_SIZE]);
void pair_link_receive(pair_link_t *p, uint64_t from, const uint8_t *bytes, size_t len);
void pair_link_tick(pair_link_t *p, uint32_t now);
