#include "shutdown_key.h"
#include "shutdown_ui.h"
#include "board_power_bus.h"
#include "device_settings.h"
#include "tracker_state.h"
#include "esp_log.h"
#include <stddef.h>

enum { FILL_MS = 1000, OFF_MS = SIDE_BUTTON_HOLD_MS + FILL_MS, NOTICE_MS = 1800 };
static side_button_t key;
static bool armed, sent;
static const char *notice;
static uint32_t released_at;

void shutdown_key_init(void)
{
    // A press that started the board must be released before it can shut down.
    key = (side_button_t){.raw_pressed = true, .stable_pressed = true};
    armed = sent = false;
    notice = NULL;
}

void shutdown_key_service(bool pressed, uint32_t now)
{
    bool edge = side_button_sample(&key, pressed, now);
    if (!armed) {
        armed = !key.stable_pressed;
        return;
    }
    // Freeze at the initial release edge while the switch settles. Send the
    // command only after release so PWR is high at the controller on shutdown.
    uint32_t held = (pressed ? now : key.raw_since) - key.pressed_since;
    if (key.stable_pressed) {
        if (edge) {
            notice = NULL;
            sent = false;
            shutdown_ui_update(0, NULL);
        }
        if (held < SIDE_BUTTON_HOLD_MS) return;
        // Once we ask the player to try again, never act on this hold.
        if (!notice) notice = device_power_off_blocker();
        if (notice) shutdown_ui_update(101, notice);
        else if (held >= OFF_MS) shutdown_ui_update(100, "Release to power off");
        else shutdown_ui_update((held - SIDE_BUTTON_HOLD_MS) * 100 / FILL_MS, "Hold to power off");
        return;
    }
    if (edge) {
        released_at = now;
        if (!notice && held >= OFF_MS) {
            notice = device_power_off_blocker();
            if (!notice) {
                ESP_LOGI("power", "PWR released after %lu ms, requesting shutdown", (unsigned long)held);
                sent = board_power_off();
                notice = sent ? "Powering off" : "Power off failed";
            }
        }
    }
    if (!edge && !notice) return;
    if (sent && now - released_at >= 1000) {
        // An acknowledged command should already have cut power.
        sent = false;
        notice = "Power off failed";
        released_at = now;
    }
    if (notice && now - released_at >= NOTICE_MS) notice = NULL;
    shutdown_ui_update(101, notice);
}
