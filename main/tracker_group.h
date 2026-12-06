#pragma once

#include "preference.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Single owner (LVGL task on the board). The transport copies outgoing
// broadcasts and delivers received frames later, with their source device ID.
// Callbacks must not reenter the engine. Device and group IDs must be
// nonzero. Service ticks are wrapping monotonic milliseconds. Edit samples
// have a separate clock and never use a raw service tick.
enum {
    GROUP_PEERS = 7, GROUP_NEARBY = 8, GROUP_NAME_MAX = 16,
    GROUP_FRAME_MAX = 250, GROUP_STORE_MAX = 352, GROUP_TAG_SIZE = 16,
    GROUP_MESSAGE_MAX = GROUP_FRAME_MAX - 14,
    GROUP_RECORD_SIZE = 29,
    GROUP_WIRE_HEADER = 12, GROUP_WIRE_VERSION = 1, GROUP_SETTINGS_VERSION = 2,
    GROUP_WIRE_MESSAGE = 5,
    GROUP_REPLY_MAX = GROUP_WIRE_HEADER + 16 + GROUP_NAME_MAX + 1 + GROUP_RECORD_SIZE * PREF_SHARED_COUNT,
};

// A transport may prioritize queues before admission. This hint never
// replaces group_receive's full envelope, membership and roster checks.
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
    // Cached validated UTC or synchronized group time, milliseconds. Zero if unavailable.
    uint64_t (*edit_time)(void *ctx);
    // Optional application topic requiring a paired tag on the complete envelope.
    uint16_t authenticated_topic, authenticated_extra;
} group_io_t;

typedef struct {
    uint64_t id;
    char name[GROUP_NAME_MAX + 1];
    uint32_t seen;
} group_nearby_t;

typedef struct {
    uint64_t counter, writer;
    uint64_t edited_ms, order_ms; // Actual sample (possibly absent), causal ordering floor.
    bool human; // Legacy counters include synthetic writes and have no known edit time.
    uint8_t value;
} group_pref_t;

// Track authenticated members across brief absences and reboot. Confirmation
// bits refer to these stable slots and only to the current radio revision.
typedef struct {
    uint64_t known[GROUP_PEERS];
    uint8_t confirmed;
    bool origin, armed, partial, finish, overflow, deferred;
} group_delivery_t;

typedef enum {
    GROUP_SHUTDOWN_IDLE, GROUP_SHUTDOWN_SENDING, GROUP_SHUTDOWN_PARTIAL,
    GROUP_SHUTDOWN_RECEIVING, GROUP_SHUTDOWN_DONE
} group_shutdown_state_t;

typedef struct {
    group_shutdown_state_t state;
    unsigned known, confirmed, busy;
    bool incoming;
} group_shutdown_status_t;

// A power-off request is deliberately absent from group_saved_t. Each
// receiver chooses a fresh challenge that only a still-live sender can echo.
typedef struct {
    group_shutdown_state_t state;
    group_delivery_t seats;
    uint64_t request, origin, challenge[GROUP_PEERS];
    uint32_t started, last_tx, first_offer, drain_since, challenged_at, last_offer, serviced;
    uint8_t busy, offers;
    bool sent, draining, start_drain;
} group_power_off_t;

typedef struct {
    uint64_t id, joining, clock; // At most one of member group ID or pending group ID.
    char name[GROUP_NAME_MAX + 1];
    group_pref_t prefs[PREF_COUNT];
    uint8_t restore_brightness;
    uint8_t prior_themes[2]; // Local, newest first, distinct from current. Empty = MTG_THEME_INVALID.
    bool radio_local_off, radio_pending; // Local policy only. Never forwarded.
    group_delivery_t delivery;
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
    uint32_t membership; // Local epoch, including leave and rejoin of the same ID.
    uint32_t generation; // Changes on status, discovery, peer or saved changes.
    uint32_t now, last_tx;
    bool discovering, due, storage_error;

    struct {
        // Stable delivery slots heard before the corresponding disk write.
        uint64_t observed[GROUP_PEERS];
        uint32_t started, last_tx, all_since, retry_at, first_offer;
        uint8_t busy, receipts, offers;
        bool active, sent, all, retry_save, overflow;
    } shutdown;
    group_power_off_t power_off;

    // Optional private service. Its storage wrapper can atomically commit
    // membership and local secrets without exposing either to the wire codec.
    void *private_ctx;
    bool (*private_store)(void *, const group_saved_t *, const uint8_t *, size_t);
    void (*private_receive)(void *, uint64_t, const uint8_t *, size_t);
    // Set only while a paired key exists. Authenticate full settings envelopes.
    bool (*auth_tag)(void *, uint64_t source, const uint8_t *, size_t, uint8_t tag[GROUP_TAG_SIZE]);
    bool admission_pending, private_due, private_changed;
} tracker_group_t;

// Pass NULL/0 for no blob. On invalid blob, returns false with standalone
// fallback initialized. The optional legacy array follows pref_at order.
// A missing legacy value uses the catalog default without an edit.
// Boot application of the resulting preferences belongs to the caller.
bool group_init(tracker_group_t *g, uint64_t device, group_io_t io,
                const uint8_t legacy[PREF_COUNT], const uint8_t *blob, size_t len);
uint8_t group_value(const tracker_group_t *g, uint16_t id);
// First non-Blackout among the committed theme and its two predecessors, or Forest.
uint8_t group_restore_theme(const tracker_group_t *g);
bool group_active(const tracker_group_t *g);
unsigned group_peer_count(const tracker_group_t *g);
bool group_create(tracker_group_t *g, uint64_t fresh_id, const char *name);
void group_discover(tracker_group_t *g, bool enabled);
bool group_join(tracker_group_t *g, uint64_t nearby_id);
// Also cancels a pending join. Keeps saved values, clears membership.
bool group_forget(tracker_group_t *g);
bool group_checkpoint(tracker_group_t *g);
// Only deliberate user commits call these. Supply only dirty fields. One atomic
// write, or no changes on failure. local_radio_off requires a radio Off edit.
typedef struct { uint16_t id; uint8_t value; } group_edit_t;
bool group_save_edits(tracker_group_t *g, const group_edit_t *edits, size_t count, bool local_radio_off);
bool group_save(tracker_group_t *g, uint16_t id, uint8_t value);
const group_pref_t *group_revision(const tracker_group_t *g, uint16_t id);
// Shared Off is inert until a separate safety/delivery decision releases
// that exact revision. An override persists even through a remote On.
bool group_radio_enabled(const tracker_group_t *g);
bool group_radio_matches(const tracker_group_t *g, const group_pref_t *expected);
bool group_release_radio(tracker_group_t *g, const group_pref_t *expected);
// Run after receiving traffic, checking live handoffs, pairing and update
// interlocks. Only this tick releases a coordinated Off for hardware use.
group_shutdown_status_t group_shutdown_status(const tracker_group_t *g);
void group_shutdown_tick(tracker_group_t *g, uint32_t now, bool busy);
bool group_shutdown_retry(tracker_group_t *g);
// An active sender can end delivery early. Receivers need a receipt or a partial decision.
bool group_shutdown_finish(tracker_group_t *g);
bool group_shutdown_later(tracker_group_t *g);
// Single-use shutdown for paired members. Tick after receiving traffic and
// checking local interlocks. A DONE result authorizes one local power-off
// while still safe. Consume it with cancel, including after a failed cut.
// On incoming requests confirmed becomes one only after the live challenge
// was answered. Sender counts acknowledge acceptance, never physical power.
bool group_power_off_available(const tracker_group_t *g);
bool group_power_off_start(tracker_group_t *g, uint64_t nonce, uint32_t now);
group_shutdown_status_t group_power_off_status(const tracker_group_t *g);
void group_power_off_tick(tracker_group_t *g, uint32_t now, bool busy, uint64_t (*nonce)(void));
bool group_power_off_retry(tracker_group_t *g, uint32_t now);
bool group_power_off_finish(tracker_group_t *g);
void group_power_off_cancel(tracker_group_t *g);
// Withdraw acceptance if the controller rejects the cut, then forget it.
void group_power_off_failed(tracker_group_t *g);

void group_tick(tracker_group_t *g, uint32_t ms);
void group_receive(tracker_group_t *g, uint64_t source, const uint8_t *bytes, size_t len);

// Optional, best-effort application broadcasts. Never persisted or forwarded.
// Payload is borrowed for the duration of the callback.
bool group_send(tracker_group_t *g, uint16_t topic, const uint8_t *data, size_t len);
