#pragma once
#include "device_power.h"
#include "tracker_group.h"

// Board owner hooks, called on the same task as settings and transfers.
void device_power_bind(tracker_group_t *group);
void device_power_saved(bool share_before_local_stop);
void device_power_service(uint32_t now, bool pairing);
void device_power_stopped(bool stopped, bool failed);
