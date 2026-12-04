#pragma once
#include "fw_install.h"

// UI publishes a permit on each tick. Any lost address or busy handoff
// permanently invalidates an in-flight attempt, even if ticks coalesce.
unsigned fw_online_permit(bool allowed);
void fw_online_tick(fw_install_t *, uint32_t now, unsigned permit, bool playing, uint32_t jitter);
