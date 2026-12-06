#pragma once

#include <stdbool.h>

typedef enum {
    OFF_HIDE, OFF_HOLD, OFF_CHOOSE, OFF_SENDING, OFF_PARTIAL, OFF_FAREWELL, OFF_RECEIVING, OFF_NOTICE
} shutdown_view_t;

typedef enum { OFF_CANCEL, OFF_ALL, OFF_RETRY, OFF_FINISH } shutdown_action_t;

// Call on the UI task. Progress is 0–100 for the physical hold. Delivery
// uses the live peer counts, and an optional message can explain a delay.
void shutdown_ui_update(shutdown_view_t view, unsigned progress, bool grouped,
                        unsigned known, unsigned confirmed, unsigned busy, const char *message);
void shutdown_key_action(shutdown_action_t action);
