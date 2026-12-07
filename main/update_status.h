#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { UPDATE_RUNNING_SIZE = 33 };

// A snapshot is a value. Keep the displayed ticket and identity with the
// Download button, including across redraws. No other field grants consent.
typedef enum {
    UPDATE_STARTING, UPDATE_DISABLED, UPDATE_IDLE, UPDATE_CHECKING, UPDATE_RESULT,
    UPDATE_OFFER, UPDATE_DOWNLOADING, UPDATE_FAILED, UPDATE_EXPIRED,
    UPDATE_READY, UPDATE_DEFERRED
} update_state_t;
typedef enum { UPDATE_NONE, UPDATE_INTERNET, UPDATE_NEARBY } update_source_t;
// Each authenticated image gets its own progress. The final two states are
// presentation only, while KEY3 holds the completed startup screen.
typedef enum {
    UPDATE_BOOT_WAIT, UPDATE_BOOT_RUNNING, UPDATE_BOOT_STAGED, UPDATE_BOOT_RESTART,
    UPDATE_BOOT_READY, UPDATE_BOOT_UNAVAILABLE
} update_boot_t;
typedef enum {
    SOURCE_IDLE, SOURCE_CHECKING, SOURCE_OFFLINE, SOURCE_NO_GROUP, SOURCE_NO_PEERS,
    SOURCE_EMPTY, SOURCE_CURRENT, SOURCE_NEWER, SOURCE_CLOCK, SOURCE_NETWORK,
    SOURCE_PROTOCOL, SOURCE_REJECTED, SOURCE_CONFLICT, SOURCE_BUSY, SOURCE_INTERRUPTED
} update_result_t;
typedef struct {
    uint64_t ticket;
    uint32_t version;
    uint8_t digest[32];
} update_identity_t;
typedef struct {
    update_state_t state;
    update_result_t internet, nearby;
    uint32_t internet_version, nearby_version; // highest eligible version at each source, or zero
    update_source_t source;
    update_identity_t candidate;
    char running[UPDATE_RUNNING_SIZE]; // app descriptor, empty if unavailable, independent of the pending version
    uint32_t failed_trial; // previous slot recovered this boot, cleared on the next check
    bool verifying, verification_failed; // final flash readback, inspection and sealing
    int progress; // -1 idle, 0..99 approved, 100 sealed
    update_boot_t startup;
    uint8_t startup_percent; // 0..99 read, 100 only after digest and native inspection pass
    bool development; // Display only. Signing and update eligibility are independent.
    bool verified, missing_seal, radio, busy, draining, choice_failed;
} update_snapshot_t;
