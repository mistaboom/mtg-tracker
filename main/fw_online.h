#pragma once
#include "fw_http.h"

// LVGL owner. Losing permission invalidates an active attempt even if
// reconnect and disconnect ticks coalesce. A permit never starts a job.
unsigned fw_online_permit(bool allowed);

// Installer owner. One explicit operation at a time. NULL approval means
// discovery only. Otherwise the approved identity is copied before return.
bool fw_online_start(unsigned permit, const fw_manifest_t *approved);
bool fw_online_busy(void);
// Pass zero to cancel. Keep ticking until completion to release borrowed
// network buffers. Returns true exactly once per successful start.
// HTTP_FOUND supplies untrusted metadata for the common candidate verifier.
bool fw_online_tick(fw_install_t *, unsigned permit, bool playing,
                    fw_result_t *result, fw_manifest_t *manifest);
