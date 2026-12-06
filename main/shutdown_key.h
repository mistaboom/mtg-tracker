#pragma once

#include <stdbool.h>
#include <stdint.h>

// Sample the physical PWR button on the UI task after waking the display.
void shutdown_key_init(void);
void shutdown_key_service(bool pressed, uint32_t now);
