#pragma once

#include "counter_inventory.h"
#include "tracker_group.h"

// Single owner, like tracker_group. All IDs are paired with the originating
// device. The object generation changes on reset or repurposing, even if the
// replacement has identical contents.
enum { TRANSFER_TOPIC = 0x4354, TRANSFER_STORE_MAX = 2500 };
typedef enum {
    TRANSFER_IDLE, TRANSFER_OFFERING, TRANSFER_CLAIMING,
    TRANSFER_ACCEPTED, // sender debited, waiting for recipient receipt
    TRANSFER_CREDITED, // recipient credited, waiting for receipt confirmation
    TRANSFER_SENT, TRANSFER_RECEIVED, TRANSFER_CANCELLED, TRANSFER_DECLINED
} transfer_phase_t;

typedef enum {
    TX_OK, TX_INVALID, TX_STACK, TX_FULL, TX_BUSY, TX_STORAGE,
    TX_NO_GROUP, TX_ALREADY_ACCEPTED
} transfer_result_t;

typedef struct {
    uint64_t sender, id, source_object;
    uint64_t recipient, claim, destination_object;
} transfer_key_t;

typedef struct {
    transfer_key_t key;
    counter_list_t selection;
    uint32_t seen, checked;
    uint64_t probe;
    uint16_t parts;
    bool ready;
} transfer_offer_t;

typedef struct {
    tracker_state_t model;
    uint64_t serial, object, group;
    transfer_phase_t phase;
    transfer_key_t key;
    counter_list_t selection;
} transfer_saved_t;

// Store must atomically replace the whole record. Return false for unchanged,
// or set uncertain and return false if even readback cannot resolve the write.
// Allocate the engine outside the board task stack. Fields are read-only for
// callers except *model, editable only when unlocked, followed by transfer_edit.
typedef struct {
    tracker_group_t *group;
    tracker_state_t *model;
    void *ctx;
    bool (*store)(void *, const uint8_t *, size_t);
    transfer_saved_t saved, draft;
    transfer_offer_t offers[GROUP_PEERS]; // Ready rows can wait across a local transaction.
    uint8_t blob[TRANSFER_STORE_MAX];
    uint32_t generation, now, last_tx, last_radio_work;
    bool settling;
    uint64_t observed_group, nonce;
    unsigned part, withdrawals;
    // Volatile local submissions for the current offer. These never imply
    // receipt, and do not participate in the decision or persisted record.
    uint32_t queued, failed;
    uint16_t queued_parts;
    bool durable, storage_error, due;
    // Store adapter sets this if it cannot determine which record survived.
    // Freeze all writes and replies until a successful cold restore.
    bool uncertain;
} transfer_t;

// On a fresh install provide a fresh nonzero seed and initial model. Otherwise
// restore from the blob, replacing *model. Do not use an engine if init fails.
bool transfer_init(transfer_t *t, tracker_group_t *group, tracker_state_t *model,
                   uint64_t seed, bool (*store)(void *, const uint8_t *, size_t),
                   void *ctx, const uint8_t *blob, size_t len);
bool transfer_locked(const transfer_t *t);
// Includes offers and the final receipt exchange. Poll after transfer_tick.
bool transfer_needs_radio(transfer_t *t, uint32_t now);
bool transfer_has_group(const transfer_t *t);
bool transfer_edit(transfer_t *t, bool new_object);
transfer_result_t transfer_send(transfer_t *t, const counter_list_t *selection);
// Logical offer identity survives rediscovery. A claim requires the full key.
bool transfer_same_offer(const transfer_key_t *a, const transfer_key_t *b);
bool transfer_same_key(const transfer_key_t *a, const transfer_key_t *b);
// Copy the entire ready key on review. This lookup returns a borrowed list
// only while the same offer is still ready for this object and discovery.
const counter_list_t *transfer_offer_selection(const transfer_t *t, const transfer_key_t *key);
transfer_result_t transfer_claim(transfer_t *t, const transfer_key_t *offer);
transfer_result_t transfer_cancel(transfer_t *t);
void transfer_tick(transfer_t *t, uint32_t ms);
void transfer_message(transfer_t *t, uint64_t from, const uint8_t *data, size_t len);
