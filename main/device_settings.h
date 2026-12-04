#pragma once

#include "tracker_group.h"
#include "counter_transfer.h"

// Load once after settings and tracker initialization. NULL means recovery
// failed. Save each local model edit, passing true for reset or replacement.
transfer_t *device_transfers(void);
void device_transfers_load(tracker_state_t *model);
bool device_tracker_save(bool new_object);

typedef struct {
    uint8_t brightness;
    uint8_t theme_id;
    uint8_t font_id;
} device_settings_t;

void device_settings_load(void);
device_settings_t device_settings_get(void);
// Start outputs after board/display initialization. Service from the LVGL task.
void device_settings_apply_saved(void);
void device_settings_service(uint32_t now, bool previewing_brightness);

bool device_settings_apply_brightness(uint8_t percent);
bool device_settings_save(uint16_t id, uint8_t value);
bool device_settings_save_brightness(uint8_t percent);
bool device_settings_save_theme(uint8_t id);
bool device_settings_save_font(uint8_t id);

const tracker_group_t *device_group(void);
bool device_group_radio_ok(void);
bool device_group_storage_ok(void);
bool device_group_create(void);
void device_group_discover(bool enable);
bool device_group_join(uint64_t id);
bool device_group_forget(void);

// Optional application messaging on the existing board instance. LVGL task
// only. TRANSFER_TOPIC and FW_PEER_TOPIC are reserved. Pass NULL to unsubscribe.
// Payloads are borrowed. The firmware listener has no context argument to bind.
void device_group_listen_firmware(group_message_fn handler);
void device_group_listen(group_message_fn handler, void *ctx);
bool device_group_send(uint16_t topic, const uint8_t *data, size_t len);
