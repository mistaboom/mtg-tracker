#pragma once
#include "counter_transfer.h"

// Internal board hooks. The UI uses device_settings.h.
void device_transfers_bind(tracker_group_t *group, tracker_state_t *model);
bool device_transfers_can_leave(void);
void device_transfers_tick(uint32_t now);
