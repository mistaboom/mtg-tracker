#pragma once

#include "preference.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Single owner (LVGL task on the board). The transport copies outgoing
// broadcasts and delivers received frames later, with their source device ID.
// Callbacks must not reenter the engine. Device and group IDs must be
// nonzero. Times are wrapping, monotonic milliseconds.
enum {
    GROUP_PEERS = 7, GROUP_NEARBY = 8, GROUP_NAME_MAX = 16,
    GROUP_FRAME_MAX = 250, GROUP_STORE_MAX = 256,
    GROUP_MESSAGE_MAX = GROUP_FRAME_MAX - 14,
};

// A transport may prioritize queues before admission. This hint never
// replaces group_receive's full envelope, membership and roster checks.
enum { GROUP_WIRE_VERSION = 1, GROUP_WIRE_MESSAGE = 5, GROUP_WIRE_HEADER = 12 };
static inline bool group_frame_topic(const uint8_t *p, size_t n, uint16_t topic)
{
    return n >= GROUP_WIRE_HEADER + 2 && p[0] == 'M' && p[1] == 'G' &&
           p[2] == GROUP_WIRE_VERSION && p[3] == GROUP_WIRE_MESSAGE &&
           p[GROUP_WIRE_HEADER] == (uint8_t)topic && p[GROUP_WIRE_HEADER + 1] == topic >> 8;
}

typedef void (*group_message_fn)(void *ctx, uint64_t source, uint16_t topic,
                                 const uint8_t *data, size_t len);

typedef struct {
    void *ctx;
    bool (*send)(void *ctx, const uint8_t *bytes, size_t len);
    bool (*store)(void *ctx, const uint8_t *bytes, size_t len);
    void (*apply)(void *ctx, uint16_t id, uint8_t value);
    group_message_fn message;
} group_io_t;

typedef struct {
    uint64_t id;
    char name[GROUP_NAME_MAX + 1];
    uint32_t seen;
} group_nearby_t;

typedef struct {
    uint64_t counter, writer;
    uint8_t value;
} group_pref_t;

typedef struct {
    uint64_t id, joining, clock; // At most one of member group ID or pending group ID.
    char name[GROUP_NAME_MAX + 1];
    group_pref_t prefs[PREF_COUNT];
} group_saved_t;

typedef struct {
    uint64_t id;
    uint32_t seen;
    bool reserved;
} group_peer_t;

typedef struct {
    group_io_t io;
    uint64_t device;
    group_saved_t saved;
    group_nearby_t nearby[GROUP_NEARBY]; // Empty slots have id == 0.
    group_peer_t peers[GROUP_PEERS];
    uint32_t generation; // Changes on status, discovery, peer or saved changes.
    uint32_t now, last_tx;
    bool discovering, due, storage_error;
    bool known[PREF_COUNT];

    // Optional private service. Its storage wrapper can atomically commit
    // membership and local secrets without exposing either to the wire codec.
    void *private_ctx;
    bool (*private_store)(void *, const group_saved_t *, const uint8_t *, size_t);
    void (*private_receive)(void *, uint64_t, const uint8_t *, size_t);
    bool admission_pending, private_due, private_changed;
} tracker_group_t;

// Pass NULL/0 for no blob. On invalid blob, returns false with standalone
// fallback initialized. Optional legacy and known arrays follow pref_at order.
// A missing/unreadable legacy value (known=false) is written on explicit Save.
// Boot application of the resulting preferences belongs to the caller.
bool group_init(tracker_group_t *g, uint64_t device, group_io_t io,
                const uint8_t legacy[PREF_COUNT], const bool known[PREF_COUNT],
                const uint8_t *blob, size_t len);
uint8_t group_value(const tracker_group_t *g, uint16_t id);
bool group_active(const tracker_group_t *g);
unsigned group_peer_count(const tracker_group_t *g);
bool group_create(tracker_group_t *g, uint64_t fresh_id, const char *name);
void group_discover(tracker_group_t *g, bool enabled);
bool group_join(tracker_group_t *g, uint64_t nearby_id);
// Also cancels a pending join. Keeps saved values, clears membership.
bool group_forget(tracker_group_t *g);
bool group_checkpoint(tracker_group_t *g);
bool group_save(tracker_group_t *g, uint16_t id, uint8_t value);
void group_tick(tracker_group_t *g, uint32_t ms);
void group_receive(tracker_group_t *g, uint64_t source, const uint8_t *bytes, size_t len);

// Optional, best-effort application broadcasts. Never persisted or forwarded.
// Payload is borrowed for the duration of the callback.
bool group_send(tracker_group_t *g, uint16_t topic, const uint8_t *data, size_t len);
