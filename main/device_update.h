#pragma once
#include "update_status.h"

void device_update_init(void);
void device_update_tick(uint32_t now, bool busy);
void device_update_inputs_ready(bool ok);

// LVGL owner only. Read on redraw/revisit without side effects. Call check
// once on intentional entry or Check again. Zero means no new check accepted.
// Keep the returned ticket even if leaving before the first worker reply.
update_snapshot_t device_update_snapshot(void);
uint64_t device_update_check(void);
void device_update_leave(uint64_t ticket); // Back / Not now, inert after approval
bool device_update_download(update_identity_t displayed); // queued, observe snapshot for result

// Poll before cutting wireless. True holds admission closed until release.
// Release on cancellation or radio restore. Local activation works throughout.
bool device_update_prepare_radio_off(void);
void device_update_release_radio(void);

// Existing guarded dialog. version is ONLY the pending prompt, never installed.
// An explicit Restart now may also revisit a deferred image locally.
bool device_update_ready(void);
uint32_t device_update_version(void);
bool device_update_choose(bool restart_now);
int device_update_progress(void);
bool device_update_block_input(void);
bool device_update_choice_failed(void);
