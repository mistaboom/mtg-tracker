#pragma once

#include "tracker_group.h"
#include "counter_transfer.h"

// Load once after settings and tracker initialization. NULL means recovery
// failed. Save each local model edit, passing true for reset or replacement.
transfer_t *device_transfers(void);
void device_transfers_load(tracker_state_t *model);
bool device_tracker_save(bool new_object);
bool device_tracker_name_hidden(void);
bool device_tracker_set_name_hidden(bool hidden);

typedef struct {
    uint8_t brightness;
    uint8_t theme_id;
    uint8_t font_id;
    bool radio, motion;
    uint8_t timeout_minutes;
} device_settings_t;

void device_settings_load(void);
// Resolve a failed read before deciding whether a Save needs group consent.
bool device_settings_ready_to_write(void);
device_settings_t device_settings_get(void);
// Start outputs after board/display initialization. Service from the LVGL task.
void device_settings_apply_saved(void);
void device_settings_service(uint32_t now, bool previewing_brightness);

bool device_settings_apply_brightness(uint8_t percent);
// Zero-initialize or clear to discard. Only touched fields live in the draft.
// Read through it on redraw so untouched fields follow incoming changes.
typedef struct {
    group_edit_t edits[PREF_COUNT];
    size_t count;
} device_settings_draft_t;
uint8_t device_draft_value(const device_settings_draft_t *draft, uint16_t id);
// A peer can match an edit and then change it again. Keep the selection
// pinned, but only offer Save while at least one field would change.
bool device_draft_dirty(const device_settings_draft_t *draft);
bool device_draft_set(device_settings_draft_t *draft, uint16_t id, uint8_t value);
// Failure leaves every selection available for correction or retry.
bool device_draft_save(device_settings_draft_t *draft, bool local_radio_off);

// Pass only deliberate edits. Radio in get() is the requested local choice.
// Use device_wireless_enabled() for operational availability during shutdown.
bool device_settings_save_edits(const group_edit_t *edits, size_t count, bool local_radio_off);
bool device_settings_save(uint16_t id, uint8_t value);
bool device_settings_reset_preferences(void);
// NULL when a deliberate shutdown can proceed, including a deferred update.
const char *device_power_off_blocker(void);
// One-time group power commands never change the saved radio preference.
bool device_group_off_available(void);
bool device_group_off_start(uint32_t now);
bool device_group_off_retry(uint32_t now);
bool device_group_off_finish(void);
void device_group_off_cancel(void);
void device_group_off_failed(void);
group_shutdown_status_t device_group_off_service(uint32_t now, bool busy);
// Returns an error message on failure. Successful factory reset restarts.
const char *device_factory_reset(void);
bool device_settings_save_brightness(uint8_t percent);
bool device_settings_save_theme(uint8_t id);
bool device_settings_save_font(uint8_t id);

const tracker_group_t *device_group(void);
bool device_group_radio_ok(void);
bool device_group_radio_transitioning(void);
bool device_group_storage_ok(void);
bool device_group_create(void);
void device_group_discover(bool enable);
bool device_group_join(uint64_t id);
bool device_group_forget(void);

// Optional application messaging on the existing board instance. LVGL task
// only. TRANSFER_TOPIC, QUICK_TOPIC and FW_PEER_TOPIC are reserved. Pass NULL to unsubscribe.
// Payloads are borrowed. The firmware listener has no context argument to bind.
void device_group_listen_firmware(group_message_fn handler);
void device_group_listen(group_message_fn handler, void *ctx);
bool device_group_send(uint16_t topic, const uint8_t *data, size_t len);
