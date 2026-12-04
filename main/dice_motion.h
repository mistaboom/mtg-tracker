#pragma once

#include "dice_roll.h"
#include <stdbool.h>

typedef enum {
    DICE_MOTION_WAIT_QUIET,
    DICE_MOTION_ARMED,
    DICE_MOTION_NUDGE,
    DICE_MOTION_ROLLING,
    DICE_MOTION_LANDING,
    DICE_MOTION_ROLL_FAILED // Prior result is parked until Retry or navigation resets the gesture.
} dice_motion_phase_t;

typedef struct {
    dice_motion_phase_t phase;
    bool have_sample, reacquire, held_stroke, changed_load, vertical_reversal, committed;
    bool have_level_zero;
    uint32_t sample_ms, phase_ms, last_drive_ms, first_stroke_ms;
    dice_vec3_t gravity, first_direction;
    dice_vec2_t rest_slope, level_zero, position, velocity;
    dice_quat_t orientation; // Die orientation relative to the tray.
    dice_vec3_t spin;        // Angular velocity about fixed tray axes, rad/s.
    dice_vec3_t free_spin;   // Extra rotation carried by a toss or interrupted landing.
    float lift;
} dice_motion_t;

// Call on entry, after leaving, or while tap owns the toss. Fresh quiet
// samples establish a baseline before another gesture can start.
void dice_motion_reset(dice_motion_t *motion);
// True only when a confirmed shake owns the roll, through its landing.
bool dice_motion_busy(const dice_motion_t *motion);

// Positive accelerometer x/y = proper acceleration right/down, including
// gravity, in g. Gyro rates in rad/s satisfy d(gravity)/dt = -gyro × gravity.
// Returns true when pose contains a new renderable frame.
bool dice_motion_sample(dice_motion_t *motion, dice_roll_t *roll, uint32_t now_ms,
                        dice_vec3_t accel_g, dice_vec3_t gyro_rad_s,
                        dice_random_fn random_word, dice_pose_t *pose);
// Tick even without a fresh sample so a lost sensor still lands. Both entry
// points use the same monotonic millisecond clock.
bool dice_motion_tick(dice_motion_t *motion, const dice_roll_t *roll,
                      uint32_t now_ms, dice_pose_t *pose);
