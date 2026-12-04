#include "dice_roll.h"
#include <assert.h>
#include <math.h>
#include <stdbool.h>

static const float pi = 3.141592654f;

dice_vec3_t dice_rotate(const dice_rotation_t *rotation, dice_vec3_t point)
{
    const float (*m)[3] = rotation->m;
    return (dice_vec3_t){
        m[0][0]*point.x + m[0][1]*point.y + m[0][2]*point.z,
        m[1][0]*point.x + m[1][1]*point.y + m[1][2]*point.z,
        m[2][0]*point.x + m[2][1]*point.y + m[2][2]*point.z
    };
}

dice_vec3_t dice_tray_up(const dice_shape_t *shape)
{
    return *shape->tray_up;
}

dice_quat_t dice_quat_product(dice_quat_t a, dice_quat_t b)
{
    return (dice_quat_t){
        a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z,
        a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y,
        a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x,
        a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w
    };
}

dice_quat_t dice_quat_unit(dice_quat_t q)
{
    float length = sqrtf(q.w*q.w + q.x*q.x + q.y*q.y + q.z*q.z);
    if (length == 0) return (dice_quat_t){.w = 1};
    float scale = 1.0f / length;
    return (dice_quat_t){q.w*scale, q.x*scale, q.y*scale, q.z*scale};
}

dice_quat_t dice_orientation(dice_vec3_t angles)
{
    float sx = sinf(angles.x * 0.5f), cx = cosf(angles.x * 0.5f);
    float sy = sinf(angles.y * 0.5f), cy = cosf(angles.y * 0.5f);
    float sz = sinf(angles.z * 0.5f), cz = cosf(angles.z * 0.5f);
    return dice_quat_unit((dice_quat_t){
        cz*cy*cx + sz*sy*sx, cz*cy*sx - sz*sy*cx,
        cz*sy*cx + sz*cy*sx, sz*cy*cx - cz*sy*sx
    });
}

dice_quat_t dice_turn(dice_quat_t q, dice_vec3_t tray_spin, float dt)
{
    float rate = sqrtf(tray_spin.x*tray_spin.x + tray_spin.y*tray_spin.y + tray_spin.z*tray_spin.z);
    if (rate == 0 || dt == 0) return q;
    float half_angle = 0.5f * rate * dt;
    float scale = sinf(half_angle) / rate;
    dice_quat_t turn = {cosf(half_angle), tray_spin.x*scale, tray_spin.y*scale, tray_spin.z*scale};
    return dice_quat_unit(dice_quat_product(turn, q));
}

dice_pose_t dice_oriented_pose(const dice_shape_t *shape, dice_quat_t q,
                              dice_vec2_t position, float lift)
{
    // Project a body-to-tray rotation through the die's camera inclination.
    float x2 = 2.0f*q.x, y2 = 2.0f*q.y, z2 = 2.0f*q.z;
    dice_rotation_t rotation = {.m = {
        {1.0f - y2*q.y - z2*q.z, x2*q.y - z2*q.w,       x2*q.z + y2*q.w},
        {x2*q.y + z2*q.w,        1.0f - x2*q.x - z2*q.z, y2*q.z - x2*q.w},
        {x2*q.z - y2*q.w,        y2*q.z + x2*q.w,       1.0f - x2*q.x - y2*q.y}
    }};
    dice_vec3_t up = dice_tray_up(shape);
    float sin_pitch = -up.y, cos_pitch = up.z;
    for (int i = 0; i < 3; ++i) {
        float y = rotation.m[1][i], z = rotation.m[2][i];
        rotation.m[1][i] = cos_pitch*y - sin_pitch*z;
        rotation.m[2][i] = sin_pitch*y + cos_pitch*z;
    }
    return (dice_pose_t){.rotation = rotation, .x = position.x, .y = position.y - lift, .lift = lift};
}

static const dice_face_t *marked_face(const dice_shape_t *shape, unsigned outcome)
{
    for (unsigned i = 0; i < shape->face_count; ++i) {
        const dice_face_t *face = &shape->faces[i];
        if (shape->marking == DICE_TIP_NUMBERS) {
            for (unsigned k = 0; k < face->vertex_count; ++k)
                if ((unsigned)face->vertices[k] + 1 == outcome) return face;
        } else if (face->value == outcome) {
            return face;
        }
    }
    // A malformed die definition has no way to display its promised result.
    assert(0 && "missing dice outcome");
    return &shape->faces[0];
}

static dice_vec3_t landing_angles(const dice_shape_t *shape, unsigned outcome, uint32_t variation)
{
    bool tip = shape->marking == DICE_TIP_NUMBERS;
    const dice_face_t *face = marked_face(shape, outcome);
    dice_vec3_t up = tip ? shape->vertices[outcome - 1] : face->normal;
    dice_vec3_t guide = tip ? face->normal : face->right;
    float lateral = hypotf(up.y, up.z);
    dice_vec3_t angles = {.x = lateral > 0.00001f ? atan2f(up.y, up.z) : 0,
                          .y = atan2f(-up.x, lateral)};
    // After leveling, align a printed face's horizontal axis with screen
    // right. On a tetrahedron aim the adjacent face toward the camera.
    float sx = sinf(angles.x), cx = cosf(angles.x);
    float gy = cx * guide.y - sx * guide.z;
    float gx = cosf(angles.y)*guide.x + sinf(angles.y)*(sx*guide.y + cx*guide.z);
    float yaw = tip ? 63.0f : 0.0f;
    float jitter = ((int)(variation & 15u) - 7) * 0.65f;
    angles.z = (yaw + jitter) * pi / 180.0f - atan2f(gy, gx);
    return angles;
}

void dice_roll_init(dice_roll_t *roll, const dice_shape_t *shape)
{
    dice_catalog_init();
    *roll = (dice_roll_t){.shape = shape, .wall_limit = dice_tray_wall_limit(480, 480, 320)};
    roll->landing = landing_angles(shape, 1, 0);
    roll->start = roll->landing;
}

bool dice_roll_start(dice_roll_t *roll, dice_random_fn random_word)
{
    const uint32_t sides = roll->shape->outcome_count;
    // Discard the short prefix so the remaining range contains an exact
    // multiple of the outcome count.
    const uint32_t cutoff = (0u - sides) % sides;
    for (unsigned attempt = 0; attempt < DICE_RANDOM_ATTEMPTS; ++attempt) {
        uint32_t word = random_word();
        if (word < cutoff) continue;

        uint32_t variation = random_word();
        // Ordinary repeats of a face are valid. Four identical full words
        // across independent draws indicate a stuck source, even for a coin.
        if (variation == word && random_word() == word && random_word() == word) return false;

        roll->start = roll->landing;
        roll->outcome = (uint8_t)(word % sides + 1);
        roll->motion_bits = variation;
        roll->landing = landing_angles(roll->shape, roll->outcome, roll->motion_bits);
        return true;
    }
    return false;
}

static float bounce_height(float t)
{
    // Each successive flight is shorter and lower. Velocity reverses at
    // ground contact while position remains continuous.
    float phase, height;
    if (t < 0.53f) {
        phase = t / 0.53f;
        height = 0.82f;
    } else if (t < 0.78f) {
        phase = (t - 0.53f) / 0.25f;
        height = 0.22f;
    } else if (t < 0.92f) {
        phase = (t - 0.78f) / 0.14f;
        height = 0.055f;
    } else {
        return 0.0f;
    }
    return 4.0f * height * phase * (1.0f - phase);
}

dice_pose_t dice_tray_pose(const dice_shape_t *shape, dice_vec3_t angles,
                          dice_vec2_t position, float lift)
{
    return dice_oriented_pose(shape, dice_orientation(angles), position, lift);
}

int32_t dice_outline_width(float pixels_per_unit)
{
    return (int32_t)fmaxf(2, roundf(pixels_per_unit / 24));
}

dice_vec2_t dice_tray_wall_limit(int32_t width, int32_t height, int32_t floor_side)
{
    float scale = floor_side / DICE_TRAY_SIDE;
    float stroke_radius = dice_outline_width(scale) * 0.5f;
    // Half the floor radius plus half the page radius, in projected model units.
    return (dice_vec2_t){((width + floor_side) * 0.25f - stroke_radius) / scale,
                         ((height + floor_side) * 0.25f - stroke_radius) / scale};
}

void dice_projected_extents(const dice_shape_t *shape, const dice_rotation_t *rotation,
                            dice_vec2_t *low, dice_vec2_t *high)
{
    dice_vec3_t first = dice_rotate(rotation, shape->vertices[0]);
    *low = *high = (dice_vec2_t){first.x, first.y};
    for (unsigned i = 1; i < shape->vertex_count; ++i) {
        dice_vec3_t vertex = dice_rotate(rotation, shape->vertices[i]);
        low->x = fminf(low->x, vertex.x);
        low->y = fminf(low->y, vertex.y);
        high->x = fmaxf(high->x, vertex.x);
        high->y = fmaxf(high->y, vertex.y);
    }
}

void dice_tray_bounds(const dice_roll_t *roll, const dice_rotation_t *rotation,
                      dice_vec2_t *min_center, dice_vec2_t *max_center)
{
    dice_vec2_t low, high;
    dice_projected_extents(roll->shape, rotation, &low, &high);
    *min_center = (dice_vec2_t){-roll->wall_limit.x - low.x, -roll->wall_limit.y - low.y};
    *max_center = (dice_vec2_t){roll->wall_limit.x - high.x, roll->wall_limit.y - high.y};
}

dice_vec3_t dice_approach_landing(const dice_roll_t *roll, dice_vec3_t from, float progress)
{
    return (dice_vec3_t){
        from.x + remainderf(roll->landing.x - from.x, 2.0f*pi) * progress,
        from.y + remainderf(roll->landing.y - from.y, 2.0f*pi) * progress,
        from.z + remainderf(roll->landing.z - from.z, 2.0f*pi) * progress
    };
}

dice_pose_t dice_roll_pose(const dice_roll_t *roll, uint32_t elapsed_ms)
{
    if (!roll->outcome || elapsed_ms >= DICE_ROLL_DURATION_MS)
        return dice_tray_pose(roll->shape, roll->landing, (dice_vec2_t){0}, 0);

    float t = (float)elapsed_ms / DICE_ROLL_DURATION_MS;
    float remaining = 1.0f - t;
    float progress = 1.0f - remaining*remaining;
    float side = (roll->motion_bits & 0x40u) ? -1.0f : 1.0f;
    float twist = (roll->motion_bits & 0x80u) ? -1.0f : 1.0f;
    float arc = sinf(pi*progress);
    dice_vec2_t position = {
        side * (0.50f + 0.012f * ((roll->motion_bits >> 8) & 15u)) * arc,
        0.18f * twist * arc
    };
    dice_vec3_t angles = dice_approach_landing(roll, roll->start, progress);
    angles.x += twist * 2.0f*pi * progress;
    angles.y += side * 4.0f*pi * progress;
    // A short rock past the resting angle and back as the last bounce dies.
    if (t > 0.78f) {
        float rock = (t - 0.78f) / 0.22f;
        angles.x += 0.16f * twist * sinf(2.0f*pi*rock) * (1.0f - rock);
    }
    return dice_tray_pose(roll->shape, angles, position, bounce_height(t));
}
