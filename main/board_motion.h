#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t time_ms;
    float x_g, y_g, z_g; // Proper acceleration in g, including gravity, right/down/out.
    // Angular rates for this screen frame; a fixed gravity vector changes by -gyro × gravity.
    float gyro_x_rad_s, gyro_y_rad_s, gyro_z_rad_s;
} board_motion_sample_t;

// Start one lifetime worker after the BSP display has initialized the shared bus.
void board_motion_init(void);
// These UI-thread calls never perform I2C or wait for the worker.
// A saved Off before worker startup also skips the boot sample.
void board_motion_request(bool enabled, bool visiting);
uint32_t board_motion_now_ms(void);
bool board_motion_read(board_motion_sample_t *sample);
