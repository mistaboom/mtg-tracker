#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { FW_MANIFEST = 144, FW_CHUNK = 208, FW_SIGNED = 80 };
typedef struct {
    uint8_t bytes[FW_MANIFEST];
} fw_manifest_t;

uint32_t fw_version(const fw_manifest_t *m);
uint32_t fw_length(const fw_manifest_t *m);
bool fw_authentic(const fw_manifest_t *m, uint32_t capacity);

// Persist atomically. A trial is recorded *before* selecting the boot slot.
typedef enum { FW_IDLE, FW_READY, FW_DEFERRED, FW_TRIAL } fw_phase_t;
typedef struct {
    uint32_t accepted, failed, candidate, phase;
    uint8_t digest[32];
} fw_record_t;

typedef enum { FW_READ_RUNNING, FW_READ_STAGED, FW_READ_RESTART, FW_READ_DOWNLOAD } fw_read_t;
typedef void (*fw_read_progress_fn)(void *ctx, fw_read_t image, uint8_t percent);

// Adapter addresses slots relative to the currently running application.
// inspect validates the native image format, exact length and embedded
// project/version. finish closes the writer even on error.
typedef struct {
    void *ctx;
    uint32_t capacity;
    bool (*manifest)(void *, bool running, fw_manifest_t *);
    bool (*read)(void *, bool running, uint32_t off, uint8_t *, size_t);
    bool (*inspect)(void *, bool running, uint32_t version, uint32_t length);
    bool (*begin)(void *);
    bool (*write)(void *, const uint8_t *, size_t);
    bool (*finish)(void *);
    void (*abort)(void *);
    bool (*seal)(void *, const fw_manifest_t *);
    bool (*save)(void *, const fw_record_t *);
    bool (*select)(void *); // select inactive and request immediate restart
    bool (*confirm)(void *);
    void (*rollback)(void *);
    fw_read_progress_fn read_progress; // optional, synchronous, at most once per whole percent
} fw_io_t;

typedef struct {
    fw_io_t io;
    fw_record_t record;
    fw_manifest_t running, incoming;
    uint32_t offset, failed_trial;
    void (*on_verify)(void); // optional worker notification before final flash readback
    bool verification_failed;
    bool healthy, writing, restarting;
} fw_install_t;

// Call after platform self-test. Pass a zero record on first provisioning.
// Also authenticates any sealed inactive USB seed. Deferred activation
// requires a fresh power-on AND a safe handoff state at boot.
bool fw_boot(fw_install_t *, fw_io_t, fw_record_t, bool trial_boot,
             bool self_test_ok, bool power_on, bool safe);
bool fw_choose(fw_install_t *, bool restart_now, bool safe);
// Explicitly revisit a deferred release without changing the durable choice on failure.
bool fw_restart_deferred(fw_install_t *, bool safe);
// Compare all signed fields. Independent valid ECDSA signatures may differ.
bool fw_same_image(const fw_manifest_t *, const fw_manifest_t *);
bool fw_eligible(const fw_install_t *, const fw_manifest_t *); // read-only, including signature
// Only after consent call fw_offer. Deliver a contiguous, bounded
// stream, stopping at the signed length. On EOF, oversize input, a false
// feed result or source abandonment, cancel any open writer. The last feed
// verifies and seals. Only a subsequent choice can select a new boot slot.
int fw_progress(const fw_install_t *); // -1 idle, 0..99 receiving, 100 sealed
bool fw_offer(fw_install_t *, const fw_manifest_t *); // opens sequential writer
bool fw_feed(fw_install_t *, uint32_t offset, const uint8_t *, size_t); // auto finish at exact length
void fw_cancel(fw_install_t *);
bool fw_serve(fw_install_t *, uint32_t offset, uint8_t *, size_t);
