#pragma once

#include "tracker_group.h"
#include "wifi_types.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// One board adapter per firmware. All public functions run on the LVGL task.
// Device identity is the station MAC in network byte order, zero on error.
uint64_t group_radio_device_id(void);
uint64_t group_radio_nonce(void);
bool group_radio_send(void *ctx, const uint8_t *data, size_t size);

// The sole station/channel owner. profile is borrowed, NULL for offline.
// busy defers optional scans and disruptive configuration during transfers.
bool group_radio_service(tracker_group_t *group, uint32_t now,
                         const wifi_profile_t *profile, bool busy);
// Startup has no RF entropy until the driver hands ownership back.
bool group_radio_transitioning(void);
bool group_radio_scan(void);
const wifi_status_t *group_radio_status(void);
bool group_radio_online(const wifi_profile_t *profile);

// Stop both station and ESP-NOW even with saved membership, a profile or a
// pending scan. Poll until complete. A failed driver cleanup is retried.
bool group_radio_suspend(bool *failed);
