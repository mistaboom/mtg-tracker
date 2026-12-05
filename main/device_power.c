#include "device_power_service.h"
#include "device_settings.h"
#include "device_update.h"

// Policy runs after draining this tick's network and transfer work. The
// group engine owns the exact edit and delivery protocol. The board owns
// whether any work still needs the radio, even for a purely local override.
static tracker_group_t *group;
static bool enabled, stopped, failed;
static power_wait_t wait;
static bool flush, flushing;
static uint32_t flush_start, last_snapshot;
static group_pref_t reviewed;
static uint64_t reviewed_group;
static bool reviewed_partial;

bool device_wireless_enabled(void) { return enabled; }

void device_power_bind(tracker_group_t *g)
{
    group = g;
    enabled = group_radio_enabled(g);
    stopped = failed = flush = flushing = false;
    wait = POWER_FREE;
    reviewed = (group_pref_t){0};
    reviewed_group = 0;
    reviewed_partial = false;
    if (!enabled) device_power_reviewed(); // Already off at boot.
    device_update_release_radio();
}

static bool requested_on(void)
{
    return !group->saved.radio_local_off && group_value(group, PREF_RADIO);
}

static void resume(void)
{
    if (!enabled) group->due = group->private_due = true;
    enabled = true;
    stopped = failed = flush = flushing = false;
    wait = POWER_FREE;
    device_update_release_radio();
}

void device_power_saved(bool share_before_local_stop)
{
    if (requested_on()) resume();
    else if (share_before_local_stop) {
        flush = true;
        flushing = false;
    }
}

static power_wait_t protected_work(uint32_t now, bool pairing)
{
    transfer_t *t = device_transfers();
    if (!device_group_storage_ok() || !t || t->uncertain) return POWER_STORAGE;
    if (transfer_needs_radio(t, now)) return POWER_TRANSFER;
    return pairing ? POWER_PAIRING : POWER_FREE;
}

void device_power_service(uint32_t now, bool pairing)
{
    power_wait_t work = protected_work(now, pairing);
    if (requested_on()) {
        resume(); // A newer On can supersede an active delivery.
        return;
    }
    // A recovered reservation takes precedence over an already saved local
    // override. Keep the same override when the handoff finally completes.
    if (!enabled && transfer_locked(device_transfers())) enabled = true;
    if (!enabled) return;

    group_shutdown_status_t delivery = group_shutdown_status(group);
    if (delivery.state == GROUP_SHUTDOWN_PARTIAL) {
        device_update_release_radio();
        wait = POWER_FREE;
        return;
    }
    wait = work;
    if (!device_update_prepare_radio_off() && wait == POWER_FREE) wait = POWER_UPDATE;
    if (flush) {
        // Local-only Off has no radio revision or delivery claim. Give other
        // edits in this Save several ordinary snapshots, then catch up on
        // reunion. Never change their clocks to encourage retransmission.
        if (!flushing || now - last_snapshot >= 300) {
            if (!flushing) flush_start = now;
            flushing = true;
            last_snapshot = now;
            group->due = true;
        }
        if (now - flush_start < 1500) return;
        flush = false;
    }
    group_shutdown_tick(group, now, wait != POWER_FREE);
    if (wait == POWER_FREE && !group_radio_enabled(group)) {
        group_discover(group, false);
        enabled = false;
    }
}

void device_power_stopped(bool done, bool error)
{
    stopped = done;
    failed = error;
}

device_power_status_t device_power_status(void)
{
    group_shutdown_status_t d = group_shutdown_status(group);
    device_power_status_t s = {
        .known = d.known, .confirmed = d.confirmed, .busy = d.busy,
        .incoming = d.incoming, .sender = !d.incoming && d.state != GROUP_SHUTDOWN_IDLE,
        .wait = wait, .deferred = group->saved.delivery.deferred,
    };
    if (requested_on()) return (device_power_status_t){0};
    if (!enabled) s.phase = failed ? POWER_ERROR : stopped ? POWER_COMPLETE : POWER_STOPPING;
    else if (d.state == GROUP_SHUTDOWN_PARTIAL) s.phase = POWER_PARTIAL;
    else if (group->shutdown.retry_save) {
        s.phase = POWER_WAITING;
        s.wait = POWER_STORAGE;
    } else if (wait != POWER_FREE) s.phase = POWER_WAITING;
    else if (group->saved.delivery.finish) s.phase = POWER_STOPPING;
    else if (s.sender || s.incoming || (group->saved.id && group->saved.radio_pending))
        s.phase = POWER_SENDING;
    else s.phase = POWER_STOPPING;
    return s;
}

bool device_power_retry(void)
{
    return enabled && group_shutdown_retry(group);
}

bool device_power_finish(void)
{
    return enabled && group_shutdown_finish(group);
}

bool device_power_later(void)
{
    if (!enabled || !group_shutdown_later(group)) return false;
    device_power_reviewed();
    return true;
}

bool device_power_needs_review(void)
{
    device_power_status_t s = device_power_status();
    if (!s.incoming || s.deferred) return false;
    return reviewed_group != group->saved.id || !group_radio_matches(group, &reviewed) ||
           (s.phase == POWER_PARTIAL && !reviewed_partial);
}

void device_power_reviewed(void)
{
    reviewed = *group_revision(group, PREF_RADIO);
    reviewed_group = group->saved.id;
    reviewed_partial = device_power_status().phase == POWER_PARTIAL;
}
