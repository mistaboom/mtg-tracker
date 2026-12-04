#pragma once

#include <stdbool.h>
#include <stdint.h>

#define DICE_ROLL_DURATION_MS 1380u
#define DICE_RANDOM_ATTEMPTS 8u
#define DICE_TRAY_SIDE 5.25f  // Width of the square floor in model units.

typedef struct { float x, y, z; } dice_vec3_t;
typedef struct { float x, y; } dice_vec2_t;
typedef struct { float w, x, y, z; } dice_quat_t;
typedef struct { float m[3][3]; } dice_rotation_t;

// Orthographic view: +x is right, +y is down, +z points toward the viewer.
// x/y position and lift are in half-edge units. The center already includes lift.
typedef struct {
    dice_rotation_t rotation;
    float x, y, lift;
} dice_pose_t;

// Each convex polygon winds outward. Its UV axes are orthonormal, with
// right cross down = normal. Coordinates and marks share this face frame.
typedef struct {
    dice_vec3_t center, normal, right, down;
    const uint8_t *vertices;
    uint8_t *neighbors; // Neighbor across edge i -> i+1.
    uint8_t vertex_count, value;
} dice_face_t;

typedef enum {
    DICE_COIN_SIDES, DICE_TIP_NUMBERS, DICE_FACE_NUMBERS
} dice_marking_t;

typedef enum {
    DICE_COIN, DICE_D4, DICE_D6, DICE_D8, DICE_D10, DICE_D12, DICE_D20, DICE_COUNT
} dice_kind_t;

typedef struct {
    const char *label;
    dice_marking_t marking;
    const dice_vec3_t *tray_up; // Unit up direction in this die's camera view.
    const dice_vec3_t *vertices;
    dice_face_t *faces; // Prepared once, then shared by every roll.
    uint8_t vertex_count, face_count, outcome_count;
} dice_shape_t;

extern const dice_shape_t dice_catalog[DICE_COUNT];
// Called at first roll initialization. Can also prepare the mesh before use
// in a standalone native renderer. Face geometry is read-only thereafter.
void dice_catalog_init(void);
dice_vec3_t dice_tray_up(const dice_shape_t *shape);
dice_vec3_t dice_rotate(const dice_rotation_t *rotation, dice_vec3_t point);
// Unit orientation in the tray, before camera pitch. Angles are Z-Y-X Euler
// rotations; the product a*b applies b first, then a.
dice_quat_t dice_orientation(dice_vec3_t angles);
dice_quat_t dice_quat_product(dice_quat_t a, dice_quat_t b);
dice_quat_t dice_quat_unit(dice_quat_t q);
// Integrate angular velocity about the tray axes in radians per second.
dice_quat_t dice_turn(dice_quat_t q, dice_vec3_t tray_spin, float dt);

typedef uint32_t (*dice_random_fn)(void);
typedef struct {
    const dice_shape_t *shape;
    dice_vec2_t wall_limit; // Absolute projected vertex limits in model units.
    dice_vec3_t start, landing; // Resting Euler angles in radians.
    uint32_t motion_bits;
    uint8_t outcome; // Zero until the first roll.
} dice_roll_t;

// Initialize a centered preview pose independently of other selections.
void dice_roll_init(dice_roll_t *roll, const dice_shape_t *shape);
// Starts from the last landing. Caller accepts only one trigger per toss.
// random_word supplies independent uniform 32-bit words, including for rejection.
// Rejection exhaustion or four identical outcome/variation/probe words return
// false and preserve the previous roll.
bool dice_roll_start(dice_roll_t *roll, dice_random_fn random_word);
dice_pose_t dice_roll_pose(const dice_roll_t *roll, uint32_t elapsed_ms);

// Shared by virtual and measured tosses. Angles are in tray coordinates;
// lift moves the screen center while keeping the projected shadow grounded.
dice_pose_t dice_tray_pose(const dice_shape_t *shape, dice_vec3_t angles,
                          dice_vec2_t position, float lift);
dice_pose_t dice_oriented_pose(const dice_shape_t *shape, dice_quat_t q,
                              dice_vec2_t position, float lift);
// Walls sit halfway between the floor outline and the edges of the page.
dice_vec2_t dice_tray_wall_limit(int32_t width, int32_t height, int32_t floor_side);
int32_t dice_outline_width(float pixels_per_unit);
// Projected silhouette bounds relative to the center of the piece, in model units.
void dice_projected_extents(const dice_shape_t *shape, const dice_rotation_t *rotation,
                            dice_vec2_t *low, dice_vec2_t *high);
// Allowed projected center coordinates, including room for the silhouette stroke.
void dice_tray_bounds(const dice_roll_t *roll, const dice_rotation_t *rotation,
                      dice_vec2_t *min_center, dice_vec2_t *max_center);
dice_vec3_t dice_approach_landing(const dice_roll_t *roll, dice_vec3_t from, float progress);
