#include "dice_motion.h"
#include <math.h>

enum {
    QUIET_ARM_MS = 300,
    FIRST_STROKE_MS = 20,
    REVERSAL_WINDOW_MS = 350,
    QUIET_LAND_MS = 240,    // Bridge zero crossings during repeated shakes.
    MAX_COAST_MS = 850,     // Settle even if the simulated piece is still gliding.
    SENSOR_GAP_MS = 125,
    LANDING_MS = 560
};

void dice_motion_reset(dice_motion_t *motion)
{
    *motion = (dice_motion_t){.phase = DICE_MOTION_WAIT_QUIET};
}

bool dice_motion_busy(const dice_motion_t *motion)
{
    return motion->committed;
}

static void arm_at_rest(dice_motion_t *m)
{
    m->phase = DICE_MOTION_ARMED;
    m->rest_slope = (dice_vec2_t){m->gravity.x, m->gravity.y};
    // A flat enclosure can report several hundredths of a g in X/Y. Learn
    // its quiet near-level reading once; subsequent held tilts are real slopes.
    if (!m->have_level_zero && hypotf(m->gravity.x, m->gravity.y) <= 0.12f &&
        fabsf(fabsf(m->gravity.z) - 1.0f) <= 0.15f) {
        m->level_zero = m->rest_slope;
        m->have_level_zero = true;
    }
}

static float magnitude(dice_vec3_t v)
{
    return sqrtf(v.x*v.x + v.y*v.y + v.z*v.z);
}

static float clamp(float value, float low, float high)
{
    return fminf(high, fmaxf(low, value));
}

// Only reverse velocity directed into the wall. A turning corner of a die can
// touch the wall even when its center is already travelling away from it.
static void hit_wall(float *position, float *speed, float low, float high)
{
    if (*position <= low) {
        *position = low;
        if (*speed < 0) *speed = *speed < -0.9f ? -0.52f * *speed : 0;
    } else if (*position >= high) {
        *position = high;
        if (*speed > 0) *speed = *speed > 0.9f ? -0.52f * *speed : 0;
    }
}

static float support_height(const dice_shape_t *shape, const dice_rotation_t *view)
{
    // Express the tray normal in the die's own axes, then find the vertex
    // touching the floor. Its depth sets the rolling radius at this instant.
    dice_vec3_t up = dice_tray_up(shape);
    dice_vec3_t normal = {
        up.y * view->m[1][0] + up.z * view->m[2][0],
        up.y * view->m[1][1] + up.z * view->m[2][1],
        up.y * view->m[1][2] + up.z * view->m[2][2]
    };
    float height = 0;
    for (unsigned i = 0; i < shape->vertex_count; ++i) {
        dice_vec3_t v = shape->vertices[i];
        height = fmaxf(height, -(normal.x*v.x + normal.y*v.y + normal.z*v.z));
    }
    return height;
}

static dice_vec3_t rolling_spin(const dice_motion_t *m, const dice_shape_t *shape,
                                const dice_rotation_t *view)
{
    // At floor contact v + omega × r = 0 in the tray plane. Recover the
    // physical Y velocity from its shorter projection onto the screen.
    // A flat coin can slide and turns over more readily during a toss.
    float turn = shape->marking == DICE_COIN_SIDES ? (m->committed ? 1.30f : 0.38f)
                                                   : 1.0f / support_height(shape, view);
    return (dice_vec3_t){-m->velocity.y * turn / dice_tray_up(shape).z, m->velocity.x * turn, 0};
}

static dice_pose_t move_die(dice_motion_t *m, const dice_roll_t *roll, dice_vec3_t accel,
                            float linear_z, float dt)
{
    // An accelerometer measures the support force per unit mass. Its negative
    // already combines downhill gravity and the inertia from moving the tray.
    // Resolve rolling friction along the velocity so diagonal input has the
    // same threshold and coast distance as movement along one axis.
    const float units_per_g = 116.0f;
    accel.x -= m->level_zero.x;
    accel.y -= m->level_zero.y;
    unsigned steps = (unsigned)ceilf(dt / 0.010f);
    float h = dt / steps;
    dice_pose_t pose = dice_oriented_pose(roll->shape, m->orientation, m->position, m->lift);
    const bool coin = roll->shape->marking == DICE_COIN_SIDES;
    for (unsigned i = 0; i < steps; ++i) {
        float vx = m->velocity.x - units_per_g * clamp(accel.x, -4, 4) * h;
        float vy = m->velocity.y - units_per_g * clamp(accel.y, -4, 4) * h;
        float speed = hypotf(vx, vy);
        float friction = (coin ? 3.6f : 2.3f) * h;
        float next_speed = fminf(26.0f, fmaxf(0, speed - friction) / (1.0f + 1.75f*h));
        float scale = speed > 0 ? next_speed / speed : 0;
        m->velocity = (dice_vec2_t){vx * scale, vy * scale};
        m->position.x += m->velocity.x * h;
        m->position.y += m->velocity.y * h;

        dice_vec3_t ground = rolling_spin(m, roll->shape, &pose.rotation);
        float blend = h / (0.055f + h);
        float flip = (coin ? 6.0f : 3.0f) * clamp(linear_z, -2, 2);
        m->free_spin.x *= 1.0f - blend;
        m->free_spin.y += (flip - m->free_spin.y) * blend;
        m->free_spin.z *= 1.0f - blend;
        m->spin = (dice_vec3_t){ground.x + m->free_spin.x, ground.y + m->free_spin.y, m->free_spin.z};
        m->orientation = dice_turn(m->orientation, m->spin, h);
        float lift = clamp(-linear_z * 0.42f, 0, 0.45f);
        m->lift += (lift - m->lift) * blend;

        pose = dice_oriented_pose(roll->shape, m->orientation, m->position, m->lift);
        dice_vec2_t low, high;
        dice_tray_bounds(roll, &pose.rotation, &low, &high);
        hit_wall(&m->position.x, &m->velocity.x, low.x, high.x);
        hit_wall(&m->position.y, &m->velocity.y, low.y + m->lift, high.y + m->lift);
        pose.x = m->position.x;
        pose.y = m->position.y - m->lift;
    }
    return pose;
}

static void begin_landing(dice_motion_t *m, uint32_t now)
{
    m->phase = DICE_MOTION_LANDING;
    m->phase_ms = now;
}

static dice_quat_t add_scaled(dice_quat_t a, dice_quat_t b, float scale)
{
    return (dice_quat_t){a.w + scale*b.w, a.x + scale*b.x, a.y + scale*b.y, a.z + scale*b.z};
}

static void landing_frame(dice_motion_t *m, const dice_roll_t *roll, uint32_t elapsed,
                          bool resume, dice_pose_t *pose)
{
    // Hermite interpolation preserves the measured velocity at release and
    // reaches the same centered, upright result as a tap with zero velocity.
    float t = (float)elapsed / LANDING_MS, rest = 1.0f - t;
    float progress = t*t * (3.0f - 2.0f*t);
    float momentum = (LANDING_MS * 0.001f) * t * rest * rest;
    dice_vec2_t position = {m->position.x * (1.0f - progress) + m->velocity.x * momentum,
                            m->position.y * (1.0f - progress) + m->velocity.y * momentum};
    // q and -q draw the same face. Pick the nearer endpoint so turning the
    // die over a pole never forces an extra revolution during centering.
    dice_quat_t start = m->orientation, end = dice_orientation(roll->landing);
    float dot = start.w*end.w + start.x*end.x + start.y*end.y + start.z*end.z;
    float sign = dot < 0 ? -1.0f : 1.0f;
    dice_quat_t delta = {sign*end.w-start.w, sign*end.x-start.x,
                         sign*end.y-start.y, sign*end.z-start.z};
    dice_quat_t half_spin = {0, m->spin.x*0.5f, m->spin.y*0.5f, m->spin.z*0.5f};
    dice_quat_t tangent = dice_quat_product(half_spin, start);
    dice_quat_t curve = add_scaled(add_scaled(start, delta, progress), tangent, momentum);
    dice_quat_t orientation = dice_quat_unit(curve);
    *pose = dice_oriented_pose(roll->shape, orientation, position, m->lift * (1.0f - progress));
    dice_vec2_t low, high;
    dice_tray_bounds(roll, &pose->rotation, &low, &high);
    pose->x = clamp(pose->x, low.x, high.x);
    pose->y = clamp(pose->y, low.y, high.y);
    if (resume) {
        float dp = 6.0f * t * rest / (LANDING_MS * 0.001f);
        float dm = rest * (1.0f - 3.0f*t);
        m->velocity.x = -m->position.x * dp + m->velocity.x * dm;
        m->velocity.y = -m->position.y * dp + m->velocity.y * dm;
        // Recover world angular velocity from the tangent of the normalized curve.
        dice_quat_t derivative = add_scaled(add_scaled((dice_quat_t){0}, delta, dp), tangent, dm);
        dice_quat_t conjugate = {orientation.w, -orientation.x, -orientation.y, -orientation.z};
        dice_quat_t angular = dice_quat_product(derivative, conjugate);
        float rate = 2.0f / sqrtf(curve.w*curve.w + curve.x*curve.x + curve.y*curve.y + curve.z*curve.z);
        dice_vec3_t ground = rolling_spin(m, roll->shape, &pose->rotation);
        m->free_spin = (dice_vec3_t){rate*angular.x - ground.x, rate*angular.y - ground.y, rate*angular.z};
        m->position = (dice_vec2_t){pose->x, pose->y + pose->lift};
        m->orientation = orientation;
        m->lift = pose->lift;
    }
}

bool dice_motion_tick(dice_motion_t *m, const dice_roll_t *roll, uint32_t now, dice_pose_t *pose)
{
    if (!m->have_sample) return false;
    uint32_t age = now - m->sample_ms;
    if (age > INT32_MAX) return false;
    bool gap = age >= SENSOR_GAP_MS;
    if (m->phase == DICE_MOTION_NUDGE || m->phase == DICE_MOTION_ROLLING) {
        uint32_t quiet = now - m->last_drive_ms;
        if (gap) {
            begin_landing(m, m->sample_ms + SENSOR_GAP_MS);
            m->reacquire = true;
        }
        else if (quiet >= QUIET_LAND_MS &&
                 (hypotf(m->velocity.x, m->velocity.y) < 0.5f || quiet >= MAX_COAST_MS))
            begin_landing(m, now);
    }
    if (m->phase != DICE_MOTION_LANDING) {
        if (gap) dice_motion_reset(m);
        return false;
    }

    uint32_t elapsed = now - m->phase_ms;
    // A queued timestamp may precede the UI tick that began landing.
    if (elapsed > INT32_MAX) return false;
    if (elapsed >= LANDING_MS) {
        *pose = dice_roll_pose(roll, DICE_ROLL_DURATION_MS);
        if (gap || m->reacquire) dice_motion_reset(m);
        else {
            // A completed settling animation has already observed quiet. A new
            // tilt may start on the very next sample at this same held angle.
            *m = (dice_motion_t){.have_sample = true,
                                 .sample_ms = m->sample_ms, .gravity = m->gravity,
                                 .have_level_zero = m->have_level_zero, .level_zero = m->level_zero};
            arm_at_rest(m);
        }
        return true;
    }

    landing_frame(m, roll, elapsed, false, pose);
    return true;
}

static dice_vec3_t estimate_linear(dice_motion_t *m, dice_vec3_t accel, dice_vec3_t gyro,
                                   float dt)
{
    // Gyro propagation prevents a quick wrist tilt from looking like a
    // translation. Rodrigues' formula preserves the length of gravity.
    float rate = magnitude(gyro);
    dice_vec3_t g = m->gravity;
    if (rate > 0.012f) {
        dice_vec3_t axis = {gyro.x / rate, gyro.y / rate, gyro.z / rate};
        float angle = rate * dt, c = cosf(angle), s = sinf(angle);
        float along = (axis.x*g.x + axis.y*g.y + axis.z*g.z) * (1.0f-c);
        m->gravity = (dice_vec3_t){
            c*g.x + along*axis.x - s*(axis.y*g.z - axis.z*g.y),
            c*g.y + along*axis.y - s*(axis.z*g.x - axis.x*g.z),
            c*g.z + along*axis.z - s*(axis.x*g.y - axis.y*g.x)
        };
    }
    dice_vec3_t linear = {accel.x - m->gravity.x, accel.y - m->gravity.y, accel.z - m->gravity.z};
    // Correct residual gyro errors and converge to a held slope. Large linear
    // accelerations during a stroke are a poor reference for orientation.
    float tau = fabsf(magnitude(accel) - 1.0f) > 0.12f ? 1.6f : 0.16f;
    float blend = dt / (tau + dt);
    m->gravity.x += linear.x * blend;
    m->gravity.y += linear.y * blend;
    m->gravity.z += linear.z * blend;
    return linear;
}

static void check_shake(dice_motion_t *m, dice_roll_t *roll, uint32_t now,
                        dice_vec3_t linear, float load, dice_random_fn random_word)
{
    float planar = hypotf(linear.x, linear.y);
    bool tracking = m->first_direction.x || m->first_direction.y || m->first_direction.z;
    if (!tracking || now - m->first_stroke_ms > REVERSAL_WINDOW_MS) {
        if (planar >= 0.45f && planar >= 0.65f * fabsf(linear.z))
            m->first_direction = (dice_vec3_t){linear.x / planar, linear.y / planar, 0};
        else if (fabsf(linear.z) >= 0.62f)
            m->first_direction = (dice_vec3_t){0, 0, copysignf(1.0f, linear.z)};
        else return;
        m->first_stroke_ms = now;
        m->held_stroke = m->changed_load = m->vertical_reversal = false;
    }
    float along = m->first_direction.x*linear.x + m->first_direction.y*linear.y +
                  m->first_direction.z*linear.z;
    bool vertical = m->first_direction.z != 0;
    float threshold = vertical ? 0.50f : 0.37f;
    if (fabsf(load - 1.0f) > 0.075f) m->changed_load = true;
    if (along >= threshold && now - m->first_stroke_ms >= FIRST_STROKE_MS) m->held_stroke = true;
    if (along > -threshold || !m->held_stroke || !m->changed_load) return;
    // A set-down can include one impact and rebound. Require the player's
    // second reversal for a deliberately up-and-down shake.
    if (vertical && !m->vertical_reversal) {
        m->first_direction.z *= -1;
        m->first_stroke_ms = now;
        m->held_stroke = false;
        m->vertical_reversal = true;
        return;
    }
    if (!dice_roll_start(roll, random_word)) {
        *m = (dice_motion_t){.phase = DICE_MOTION_ROLL_FAILED};
        return;
    }
    m->committed = true;
    m->phase = DICE_MOTION_ROLLING;
}

bool dice_motion_sample(dice_motion_t *m, dice_roll_t *roll, uint32_t now, dice_vec3_t accel,
                        dice_vec3_t gyro, dice_random_fn random_word, dice_pose_t *pose)
{
    if (m->phase == DICE_MOTION_ROLL_FAILED) return false;
    bool changed = dice_motion_tick(m, roll, now, pose);
    if (!isfinite(accel.x) || !isfinite(accel.y) || !isfinite(accel.z) ||
        !isfinite(gyro.x) || !isfinite(gyro.y) || !isfinite(gyro.z)) return changed;
    if (!m->have_sample) {
        m->have_sample = true;
        m->gravity = accel;
        m->phase_ms = m->sample_ms = now;
        return changed;
    }
    uint32_t interval = now - m->sample_ms;
    if (!interval || interval > INT32_MAX) return changed;
    m->sample_ms = now;
    if (interval >= SENSOR_GAP_MS || m->reacquire) {
        m->reacquire = false;
        // Fresh data after an outage cannot describe the motion we missed.
        m->gravity = accel;
        m->rest_slope = (dice_vec2_t){accel.x, accel.y};
        return changed;
    }
    float dt = interval * 0.001f;
    dice_vec3_t linear = estimate_linear(m, accel, gyro, dt);
    float planar = hypotf(linear.x, linear.y);
    float load = magnitude(accel);
    // 0.20 rad/s tolerates stationary gyro bias on this part. Slow cumulative
    // changes in tilt can still wake the piece through the resting slope below.
    bool active = planar > 0.065f || fabsf(linear.z) > 0.14f || magnitude(gyro) > 0.20f;

    if (m->phase == DICE_MOTION_WAIT_QUIET) {
        if (active || fabsf(load - 1.0f) > 0.15f)
            m->phase_ms = now;
        else if (now - m->phase_ms >= QUIET_ARM_MS) arm_at_rest(m);
        return changed;
    }
    // Use the filtered gravity direction for slope. A brief sideways
    // acceleration during a flat twist should not masquerade as a tilt.
    float tilt_change = hypotf(m->gravity.x - m->rest_slope.x, m->gravity.y - m->rest_slope.y);
    bool push = planar > 0.065f || fabsf(linear.z) >= 0.16f;
    if (m->phase == DICE_MOTION_LANDING) {
        uint32_t elapsed = now - m->phase_ms;
        if (elapsed > INT32_MAX || (!push && tilt_change < 0.055f)) return changed;
        // Put the piece back under the hand from its interpolated position
        // and tangent. A resumed shake continues with its one selected result.
        landing_frame(m, roll, elapsed, true, pose);
        m->phase = m->committed ? DICE_MOTION_ROLLING : DICE_MOTION_NUDGE;
        m->first_direction = (dice_vec3_t){0};
        m->last_drive_ms = now;
    }
    if (m->phase == DICE_MOTION_ARMED) {
        // A held inclination after landing is quiet, even when the downhill
        // force is large. Distinguish a new tilt from holding that same pose.
        if (tilt_change < 0.045f && !push) return changed;
        m->phase = DICE_MOTION_NUDGE;
        m->orientation = dice_orientation(roll->landing);
        m->last_drive_ms = now;
    }
    // Small cumulative slope changes capture very slow wrist turns that stay
    // below the gyro threshold. Freeze this reference throughout a landing.
    if (active || tilt_change >= 0.025f) {
        m->rest_slope = (dice_vec2_t){m->gravity.x, m->gravity.y};
        m->last_drive_ms = now;
    }
    if (m->phase == DICE_MOTION_NUDGE) {
        check_shake(m, roll, now, linear, load, random_word);
        if (m->phase == DICE_MOTION_ROLL_FAILED) {
            *pose = dice_roll_pose(roll, DICE_ROLL_DURATION_MS);
            return true;
        }
    }
    *pose = move_die(m, roll, accel, linear.z, dt);
    return true;
}
