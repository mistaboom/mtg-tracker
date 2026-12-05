#pragma once
#include "fw_install.h"
#include "tracker_group.h"

enum { FW_PEER_TOPIC = 0x4657 };

// One worker owns this object and its installer. Feed only messages admitted
// by the current group. Reset on membership changes. send copies the packet.
// found borrows an untrusted manifest for the duration of the callback only.
typedef bool (*fw_peer_send_fn)(void *, const uint8_t *, size_t);
typedef void (*fw_peer_found_fn)(void *, uint64_t from, const fw_manifest_t *);

typedef struct {
    uint64_t id, nonce, challenge;
    uint32_t offset, seen;
    bool announce, answered, requested, serving, begun;
} fw_remote_t;

typedef struct {
    fw_install_t *install;
    fw_peer_send_fn send;
    void *ctx;
    fw_peer_found_fn found;
    void *found_ctx;
    uint64_t self, source, nonce, challenge, next_challenge;
    struct { uint64_t id, challenge; } offers[GROUP_PEERS];
    fw_remote_t remote[GROUP_PEERS];
    uint32_t now, sent, requested;
    unsigned next, attempts;
    bool started, pull_turn, downloading, query_queued;
} fw_peer_t;

void fw_peer_init(fw_peer_t *, fw_install_t *, uint64_t self, fw_peer_send_fn, void *ctx);
// Seed once after init with fresh boot randomness. Zero disables serving.
// Membership resets discard sessions but keep advancing the challenge counter.
void fw_peer_seed(fw_peer_t *, uint64_t seed);
void fw_peer_reset(fw_peer_t *);
void fw_peer_receive(fw_peer_t *, uint64_t from, const uint8_t *, size_t);
void fw_peer_tick(fw_peer_t *, uint32_t now);

// Use a fresh nonzero nonce per check, including across boots. The owner
// closes discovery at its deadline, verifies and ranks all replies, and
// passes the same nonce and exact candidate back only on explicit approval.
// Stop leaves unrelated requests to serve our running slot intact.
void fw_peer_check(fw_peer_t *, uint64_t nonce, fw_peer_found_fn found, void *ctx);
void fw_peer_stop(fw_peer_t *);
bool fw_peer_download(fw_peer_t *, uint64_t source, uint64_t nonce, const fw_manifest_t *approved);
bool fw_peer_busy(const fw_peer_t *);
