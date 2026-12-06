#include "shutdown_key.h"
#include "shutdown_ui.h"
#include "board_power_bus.h"
#include "device_settings.h"
#include "tracker_state.h"
#include "ui_theme.h"

enum { FILL_MS = 2000, OFF_MS = SIDE_BUTTON_HOLD_MS + FILL_MS, NOTICE_MS = 1800 };
static side_button_t key;
static shutdown_view_t view;
static bool armed, holding, wait_touch, selected_all, sending, sent;
static uint64_t selected_group;
static uint32_t selected_membership, notice_at;
static const char *notice;

static void show(shutdown_view_t next, unsigned progress, const char *message)
{
    view = next;
    shutdown_ui_update(next, progress, next == OFF_CHOOSE && device_group_off_available(),
                       0, 0, 0, message);
}

void shutdown_key_init(void)
{
    // Ignore the press that started the board until it has been released.
    key = (side_button_t){.raw_pressed = true, .stable_pressed = true};
    armed = holding = wait_touch = selected_all = sending = sent = false;
    notice = NULL;
    view = OFF_HIDE;
}

bool shutdown_key_active(void)
{
    return view != OFF_HIDE;
}

static void report(const char *message, uint32_t now)
{
    notice = message;
    notice_at = now;
    show(message ? OFF_NOTICE : OFF_HIDE, 0, message);
}

static void power_off(uint32_t now)
{
    // Recheck after inbound traffic and immediately before the physical cut.
    const char *blocked = device_power_off_blocker();
    sent = !blocked && board_power_off();
    if (!sent) device_group_off_failed();
    report(blocked ? blocked : sent ? "Powering off" : "Power off failed", now);
}

void shutdown_key_action(shutdown_action_t action)
{
    // Leave destruction of the tapped button to the next service tick.
    switch (action) {
    case OFF_CANCEL:
        device_group_off_cancel();
        sending = holding = wait_touch = selected_all = false;
        armed = false;
        notice = NULL;
        break;
    case OFF_ALL:
        if (view != OFF_CHOOSE || !holding) break;
        wait_touch = false; // A tap spanning PWR release selected a real action.
        selected_all = true;
        selected_group = device_group()->saved.id;
        selected_membership = device_group()->membership;
        break;
    case OFF_RETRY:
        if (view == OFF_PARTIAL) device_group_off_retry(lv_tick_get());
        break;
    case OFF_FINISH:
        if (view == OFF_PARTIAL) device_group_off_finish();
        break;
    }
}

static void hold(uint32_t held)
{
    if (held < SIDE_BUTTON_HOLD_MS) return;
    // A warning cancels this attempt even if the blocker clears mid-press.
    if (!notice) notice = device_power_off_blocker();
    if (notice) show(OFF_NOTICE, 0, notice);
    else if (held < OFF_MS) show(OFF_HOLD, (held - SIDE_BUTTON_HOLD_MS) * 100 / FILL_MS, NULL);
    else show(selected_all ? OFF_RELEASE : OFF_CHOOSE, 100, NULL);
}

static void release(uint32_t held, uint32_t now)
{
    holding = false;
    if (notice) {
        report(notice, now);
    } else if (held < OFF_MS || wait_touch) {
        report(NULL, now);
    } else if (!selected_all) {
        power_off(now);
    } else {
        const char *blocked = device_power_off_blocker();
        if (blocked) report(blocked, now);
        else if (selected_group != device_group()->saved.id ||
                 selected_membership != device_group()->membership || !device_group_off_start(now))
            report("Group unavailable", now);
        else sending = true;
    }
}

static void service_group(group_shutdown_status_t status, uint32_t now, bool busy)
{
    if (status.state == GROUP_SHUTDOWN_DONE) {
        // A pressed Cancel must get its release before we commit to shutdown.
        if (busy) return;
        sending = false;
        power_off(now);
    } else if (status.state == GROUP_SHUTDOWN_SENDING || status.state == GROUP_SHUTDOWN_PARTIAL) {
        view = status.state == GROUP_SHUTDOWN_PARTIAL ? OFF_PARTIAL : OFF_SENDING;
        shutdown_ui_update(view, 0, false, status.known, status.confirmed, status.busy, NULL);
    } else if (sending) {
        sending = false;
        report("Group shutdown stopped", now);
    } else if (status.incoming && status.confirmed && !device_power_off_blocker()) {
        // Provisional requests and busy replies must leave local work usable.
        show(OFF_RECEIVING, 0, "Preparing to power off");
    } else if (!notice && view != OFF_HIDE) {
        show(OFF_HIDE, 0, NULL);
    }
}

void shutdown_key_service(bool pressed, bool side_down, uint32_t now)
{
    // Keep the live exchange until power disappears. If the command was
    // acknowledged but the board is still running, withdraw acceptance.
    if (sent) {
        if (now - notice_at < 1000) return;
        sent = false;
        device_group_off_failed();
        report("Power off failed", now);
    }
    bool edge = side_button_sample(&key, pressed, now);
    if (!armed && !key.stable_pressed) armed = true;
    if (edge && pressed && armed && !sending) {
        holding = true;
        wait_touch = selected_all = false;
        notice = NULL;
        show(OFF_HIDE, 0, NULL);
    }

    bool touching = mtg_input_pressed();
    if (holding) {
        // Freeze timing at the initial release edge while the switch settles.
        // If PWR comes up under a finger, let that tap finish. A missed tap
        // must never fall through to an unintended local shutdown.
        uint32_t held = (pressed ? now : key.raw_since) - key.pressed_since;
        if (!pressed && touching && held >= OFF_MS) wait_touch = true;
        if (key.stable_pressed) hold(held);
        else if (!touching || !wait_touch) release(held, now);
    }

    if (sent) return;
    bool busy = pressed || key.stable_pressed || holding || touching || side_down;
    group_shutdown_status_t status = device_group_off_service(now, busy);
    if (holding) return;
    if (notice && now - notice_at >= NOTICE_MS) notice = NULL;
    service_group(status, now, busy);
}
