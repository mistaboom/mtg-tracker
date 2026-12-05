#pragma once
#include <stdbool.h>

// LVGL owner. Enabled means nearby/router operations are permitted. During a
// protected handoff this can stay true after the user has saved Off.
bool device_wireless_enabled(void);

typedef enum {
    POWER_IDLE, POWER_WAITING, POWER_SENDING, POWER_PARTIAL, POWER_COMPLETE,
    POWER_STOPPING, POWER_ERROR
} device_power_phase_t;
typedef enum { POWER_FREE, POWER_TRANSFER, POWER_PAIRING, POWER_UPDATE, POWER_STORAGE } power_wait_t;
typedef struct {
    device_power_phase_t phase;
    power_wait_t wait;
    unsigned known, confirmed, busy;
    bool sender, deferred, incoming;
} device_power_status_t;

device_power_status_t device_power_status(void);
bool device_power_retry(void);
bool device_power_finish(void);
bool device_power_later(void);

// Announce a received change once when idle play can yield. A later missing
// confirmation is a new decision. Neither notification changes a preference.
bool device_power_needs_review(void);
void device_power_reviewed(void);
