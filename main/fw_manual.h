#pragma once
#include "fw_peer.h"
#include "update_status.h"

// One worker owns the service, both transports and the installer. The board
// supplies a fresh random wire nonce per check and a membership generation
// which changes even on leave/rejoin of the same group.
typedef struct {
    uint32_t now, membership;
    unsigned permit; // zero without a usable internet connection
    bool radio, grouped, handoff, playing;
} fw_environment_t;
typedef struct {
    fw_install_t *install;
    fw_peer_t *peer;
    update_snapshot_t view;
    fw_environment_t env;
    fw_manifest_t best;
    uint64_t from, nonce;
    uint32_t started, offered;
    bool searching, online, conflict;
} fw_manual_t;

void fw_manual_init(fw_manual_t *, fw_install_t *, fw_peer_t *, const char *running);
bool fw_manual_check(fw_manual_t *, uint64_t ticket, uint64_t nonce);
void fw_manual_leave(fw_manual_t *, uint64_t ticket);
bool fw_manual_download(fw_manual_t *, const update_identity_t *displayed);
// Refresh after an inbound batch or a local restart decision, without
// sending another packet or advancing a timer.
void fw_manual_refresh(fw_manual_t *);
void fw_manual_tick(fw_manual_t *, fw_environment_t);
bool fw_identity_equal(const update_identity_t *, const update_identity_t *);
