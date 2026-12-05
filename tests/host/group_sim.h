#pragma once

#include "counter_transfer.h"
#include "wifi_sync.h"

// Eight seats plus one visitor to exercise the capacity boundary. The air
// carries opaque production frames. It knows nothing about membership.
enum { SIM_NODES = 9, SIM_QUEUE = 128 };
typedef struct {
    uint64_t source;
    uint8_t channel;
    unsigned recipients;
    size_t len;
    uint8_t bytes[GROUP_FRAME_MAX];
} sim_frame_t;

typedef struct sim sim_t;
typedef struct sim_node {
    sim_t *air;
    uint64_t id;
    unsigned links;
    bool on, fail_store, fail_send;
    uint32_t ms;
    uint64_t edit_ms; // Optional retained edit clock, independent of rebooting service time.
    tracker_group_t group;
    // Optional physical channel and private-service hooks. Zero retains
    // the original single-channel simulation for the gameplay suites.
    uint8_t channel;
    bool (*restore)(struct sim_node *, group_io_t);
    void (*service)(struct sim_node *);
    void (*hear)(struct sim_node *, const sim_frame_t *);
    uint8_t flash[WIFI_STORE_MAX];
    size_t len;
    unsigned commits, sends, applies, messages;
    uint8_t applied[PREF_COUNT];
    uint64_t sender;
    uint16_t topic;
    size_t message_len;
    uint8_t message[GROUP_FRAME_MAX];

    // Opt-in gameplay service. Its atomic store is independent of group_v1.
    bool transfers, uncertain_store; // With fail_store, the old blob survives. Otherwise the new one does.
    uint64_t next_seed;
    tracker_state_t tracker;
    transfer_t transfer;
    uint8_t game_flash[TRANSFER_STORE_MAX];
    size_t game_len;
    unsigned game_commits;
} sim_node_t;

struct sim {
    sim_node_t node[SIM_NODES];
    sim_frame_t queue[SIM_QUEUE];
    unsigned pending;
    size_t largest_frame;
};

// Historical MS1 fixture, independent of the current codec. Negative font omits that row.
size_t sim_legacy_member(uint8_t *out, uint64_t table, uint64_t writer, int font);
void sim_init(sim_t *air, unsigned count);
void sim_enable_transfers(sim_node_t *node);
void sim_off(sim_node_t *node);
void sim_boot(sim_node_t *node);
void sim_connect(sim_t *air, unsigned a, unsigned b, bool connected);

// Advance each running clock independently of delivery. Remove any frame
// to lose it, replay it later, duplicate it, or limit which peers hear it.
void sim_tick(sim_t *air, uint32_t ms);
sim_frame_t sim_take(sim_t *air, unsigned index);
void sim_deliver(sim_t *air, const sim_frame_t *frame);
void sim_flush(sim_t *air);
void sim_run(sim_t *air, uint32_t ms);
