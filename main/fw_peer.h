#pragma once
#include "fw_install.h"
#include "tracker_group.h"

enum { FW_PEER_TOPIC = 0x4657 };

// A single worker owns this object and its installer. Feed only messages
// admitted by the current group. Skip receive and tick during handoffs.
// Reset on membership changes. send must copy the packet before returning.
typedef bool (*fw_peer_send_fn)(void *, const uint8_t *, size_t);

typedef struct {
    uint64_t id;
    uint32_t offset, failed_at;
    uint8_t failures;
    bool requested;
} fw_remote_t;

typedef struct {
    fw_install_t *install;
    fw_peer_send_fn send;
    void *ctx;
    uint64_t self, source;
    fw_remote_t remote[GROUP_PEERS];
    uint32_t now, sent, advertised, requested, orphaned, checked;
    unsigned next, attempts;
    bool started, checking, pull_turn, downloading;
} fw_peer_t;

void fw_peer_init(fw_peer_t *, fw_install_t *, uint64_t self, fw_peer_send_fn, void *ctx);
void fw_peer_reset(fw_peer_t *);
void fw_peer_receive(fw_peer_t *, uint64_t from, const uint8_t *, size_t);
void fw_peer_tick(fw_peer_t *, uint32_t now);
