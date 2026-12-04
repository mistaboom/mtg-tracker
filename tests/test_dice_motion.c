#include "dice_motion.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { SAMPLE_MS = 20 };
static const dice_vec3_t flat = {0, 0, 1};
static unsigned random_words;

static uint32_t fixed_throw(void)
{
    assert(random_words < 2); // Any extra trigger fails at the source.
    return random_words++ == 0 ? 9u : 0x81fe32b7u; // Land on four.
}

typedef struct {
    uint32_t now;
    dice_motion_t motion;
    dice_roll_t roll;
    dice_pose_t pose;
    float travel, tumble;
} trace_t;

static float rotation_change(const dice_pose_t *a, const dice_pose_t *b)
{
    float sum = 0;
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned col = 0; col < 3; ++col) {
            float d = a->rotation.m[row][col] - b->rotation.m[row][col];
            sum += d * d;
        }
    return sqrtf(sum);
}

static void samples_with_gyro(trace_t *t, dice_vec3_t acceleration, dice_vec3_t gyro, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        dice_pose_t previous = t->pose;
        t->now += SAMPLE_MS;
        dice_motion_sample(&t->motion, &t->roll, t->now, acceleration, gyro, fixed_throw, &t->pose);
        dice_motion_tick(&t->motion, &t->roll, t->now, &t->pose);
        dice_vec2_t low, high;
        dice_tray_bounds(&t->roll, &t->pose.rotation, &low, &high);
        assert(t->pose.x >= low.x - 0.0001f && t->pose.x <= high.x + 0.0001f);
        assert(t->pose.y >= low.y - 0.0001f && t->pose.y <= high.y + 0.0001f);
        t->travel += fabsf(t->pose.x - previous.x);
        t->tumble += rotation_change(&previous, &t->pose);
    }
}

static void samples(trace_t *t, dice_vec3_t acceleration, unsigned count)
{
    samples_with_gyro(t, acceleration, (dice_vec3_t){0}, count);
}

static void prepare(trace_t *t)
{
    *t = (trace_t){0};
    random_words = 0;
    dice_roll_init(&t->roll, &dice_catalog[DICE_D6]);
    dice_motion_reset(&t->motion);
    t->pose = dice_roll_pose(&t->roll, DICE_ROLL_DURATION_MS);
    samples(t, flat, 40);
    assert(!random_words);
}

static void shake(trace_t *t, float strength)
{
    dice_vec3_t right = {strength, 0, 1}, left = {-strength, 0, 1};
    samples(t, right, 4);
    assert(t->pose.x < 0 && random_words == 0);
    samples(t, left, 5);
    float last_x = t->pose.x;
    samples(t, left, 1);
    assert(t->pose.x > last_x);
    assert(random_words == 2 && t->roll.outcome == 4);
    for (unsigned i = 0; i < 12; ++i) {
        samples(t, right, 5);
        samples(t, left, 5);
    }
    assert(dice_motion_busy(&t->motion) && random_words == 2);
}

static void assert_landed(const trace_t *t)
{
    dice_pose_t target = dice_roll_pose(&t->roll, DICE_ROLL_DURATION_MS);
    assert(!dice_motion_busy(&t->motion));
    assert(rotation_change(&t->pose, &target) < 0.001f);
    assert(fabsf(t->pose.x) + fabsf(t->pose.y) + fabsf(t->pose.lift) < 0.001f);
    const dice_shape_t *d6 = &dice_catalog[DICE_D6];
    assert(d6->marking == DICE_FACE_NUMBERS);
    unsigned value = 0;
    float top = -1.0f;
    for (unsigned i = 0; i < d6->face_count; ++i) {
        float facing = dice_rotate(&t->pose.rotation, d6->faces[i].normal).z;
        if (facing > top) {
            top = facing;
            value = d6->faces[i].value;
        }
    }
    assert(value == 4);
}

static void test_strength_and_landing(void)
{
    trace_t gentle, strong;
    prepare(&gentle);
    shake(&gentle, 1.0f);
    prepare(&strong);
    shake(&strong, 2.0f);
    assert(strong.travel > gentle.travel && strong.tumble > gentle.tumble);

    // Check the final animated frame joins the parked face continuously.
    bool saw_finish = false;
    for (unsigned i = 0; i < 100; ++i) {
        bool was_busy = dice_motion_busy(&strong.motion);
        dice_pose_t previous = strong.pose;
        samples(&strong, flat, 1);
        if (was_busy && !dice_motion_busy(&strong.motion)) {
            assert(rotation_change(&previous, &strong.pose) < 0.18f);
            assert(fabsf(previous.x - strong.pose.x) + fabsf(previous.y - strong.pose.y) < 0.1f);
            saw_finish = true;
        }
    }
    assert(saw_finish);
    assert_landed(&strong);

    // If the sensor disappears mid-shake, the selected result still lands.
    for (unsigned i = 0; i < 100; ++i) {
        gentle.now += SAMPLE_MS;
        dice_motion_tick(&gentle.motion, &gentle.roll, gentle.now, &gentle.pose);
    }
    assert_landed(&gentle);
}

static void test_set_down(void)
{
    trace_t t;
    prepare(&t);
    samples(&t, (dice_vec3_t){0.4f, 0.1f, 3.2f}, 2);
    samples(&t, flat, 60);
    samples(&t, (dice_vec3_t){1.5f, 0, 1}, 2);
    samples(&t, flat, 60);
    assert(!random_words && !t.roll.outcome && !dice_motion_busy(&t.motion));
}

// Center of the actual face, edge or tip at the extremum, in body coordinates.
static dice_vec3_t support_point(const dice_shape_t *shape, const dice_pose_t *pose, float sign)
{
    dice_vec3_t up = dice_tray_up(shape);
    float maximum = -INFINITY;
    unsigned count = 0;
    dice_vec3_t center = {0};
    for (unsigned i = 0; i < shape->vertex_count; ++i) {
        dice_vec3_t p = shape->vertices[i], r = dice_rotate(&pose->rotation, p);
        float height = sign * (r.x*up.x + r.y*up.y + r.z*up.z);
        if (height < maximum - 0.0001f) continue;
        if (height > maximum + 0.0001f) {
            maximum = height;
            count = 0;
            center = (dice_vec3_t){0};
        }
        center.x += p.x;
        center.y += p.y;
        center.z += p.z;
        ++count;
    }
    return (dice_vec3_t){center.x/count, center.y/count, center.z/count};
}

static const uint32_t *script_words;
static unsigned script_count, script_read;

static uint32_t read_script_word(void)
{
    assert(script_read < script_count);
    return script_words[script_read++];
}

static bool roll_from_words(dice_roll_t *roll, const uint32_t *words, unsigned count)
{
    script_words = words;
    script_count = count;
    script_read = 0;
    bool started = dice_roll_start(roll, read_script_word);
    assert(script_read == script_count);
    script_words = NULL;
    return started;
}

static void test_roll_direction(void)
{
    const dice_vec2_t directions[] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {0.6f, -0.8f}};
    for (unsigned kind = DICE_COIN; kind < DICE_COUNT; ++kind) {
        const dice_shape_t *shape = &dice_catalog[kind];
        dice_vec3_t up = dice_tray_up(shape);
        for (unsigned face = 1; face <= shape->outcome_count; ++face) {
            for (unsigned i = 0; i < sizeof directions / sizeof directions[0]; ++i) {
                trace_t t;
                prepare(&t);
                dice_roll_init(&t.roll, shape);
                uint32_t word = shape->outcome_count + face - 1;
                // Preserve this face's original motion variation. A distinct
                // third word confirms the source after the matching pair.
                assert(roll_from_words(&t.roll, (uint32_t[]){word, word, ~word}, 3));
                assert(t.roll.outcome == face);
                t.pose = dice_roll_pose(&t.roll, DICE_ROLL_DURATION_MS);
                dice_pose_t before = t.pose;
                dice_vec2_t dir = directions[i];
                samples(&t, (dice_vec3_t){-0.30f*dir.x, -0.30f*dir.y, 1}, 3);
                assert(t.pose.x*dir.x + t.pose.y*dir.y > 0.03f && !random_words);
                float cx = t.pose.x - before.x;
                float cy = (t.pose.y - before.y) / up.z;
                float travel = hypotf(cx, cy);
                for (int sign = -1; sign <= 1; sign += 2) {
                    dice_vec3_t p = support_point(shape, &before, sign);
                    dice_vec3_t a = dice_rotate(&before.rotation, p);
                    dice_vec3_t b = dice_rotate(&t.pose.rotation, p);
                    // Undo the renderer's camera pitch to measure tangential
                    // displacement. Relative to the center the floor contact
                    // must rotate against travel and the top must roll ahead.
                    float dx = b.x - a.x;
                    float dy = up.z*(b.y - a.y) - up.y*(b.z - a.z);
                    float along = (dx*cx + dy*cy) / travel;
                    bool follows_roll = sign * along > 0.0001f &&
                                        sign * along > 0.9f * hypotf(dx, dy);
                    if (!follows_roll)
                        fprintf(stderr, "%s face %u moving (%g,%g): %s rotated (%g,%g)\n",
                                shape->label, face, dir.x, dir.y, sign > 0 ? "top" : "contact", dx, dy);
                    assert(follows_roll);
                    // Over these first 60 ms, the bottom face shifts contact
                    // toward its leading edge. Its original centroid stays
                    // near the same place on the floor while the center travels.
                    if (sign < 0 && kind != DICE_COIN)
                        assert(fabsf(travel + along) < 0.18f * travel);
                }
            }
        }
    }
}

static void test_downhill_tray(void)
{
    // Start below the old trigger threshold. Every shape, including the coin,
    // rolls into the wall; a steady hold returns its original face to center.
    for (int kind = DICE_COIN; kind < DICE_COUNT; ++kind) {
        trace_t t;
        prepare(&t);
        dice_roll_init(&t.roll, &dice_catalog[kind]);
        t.pose = dice_roll_pose(&t.roll, DICE_ROLL_DURATION_MS);
        dice_vec3_t tilted = flat;
        bool bounced = false;
        for (unsigned i = 1; i <= 40; ++i) {
            float angle = 0.016f * i;
            tilted = (dice_vec3_t){-sinf(angle), 0, cosf(angle)};
            float previous_v = t.motion.velocity.x;
            samples_with_gyro(&t, tilted, (dice_vec3_t){0, 0.8f, 0}, 1);
            if (previous_v > 0.9f && t.motion.velocity.x < 0) {
                dice_vec2_t low, high;
                dice_tray_bounds(&t.roll, &t.pose.rotation, &low, &high);
                if (t.pose.x > high.x - 0.06f) bounced = true;
            }
        }
        assert(bounced);
        samples(&t, tilted, 100);
        dice_pose_t target = dice_roll_pose(&t.roll, DICE_ROLL_DURATION_MS);
        assert(t.motion.phase == DICE_MOTION_ARMED && !random_words);
        assert(t.pose.x == 0 && t.pose.y == 0 && rotation_change(&t.pose, &target) < 0.001f);
    }
}

static void test_flat_rotation_and_gentle_tilt(void)
{
    // Rest reading from the tracker. Twisting it about an off-center pivot
    // adds brief, opposing acceleration pulses at the start and end of yaw.
    const dice_vec3_t still = {0.024f, 0.074f, 0.996f};
    for (unsigned kind = 0; kind < DICE_COUNT; ++kind) {
        trace_t t = {0};
        dice_roll_init(&t.roll, &dice_catalog[kind]);
        t.pose = dice_roll_pose(&t.roll, DICE_ROLL_DURATION_MS);
        random_words = 0;
        dice_motion_reset(&t.motion);
        samples(&t, still, 40);
        for (int direction = -1; direction <= 1; direction += 2) {
            for (int i = 0; i <= 8; ++i) {
                dice_vec3_t accel = still;
                if (i == 0) accel.x += direction * 0.05f;
                if (i == 8) accel.x -= direction * 0.05f;
                dice_vec3_t gyro = {0, 0, i < 8 ? direction * 0.44f : 0};
                samples_with_gyro(&t, accel, gyro, 1);
                assert(t.motion.phase == DICE_MOTION_ARMED && !t.pose.x && !t.pose.y);
            }

            // A five-degree tilt about Y should move only along X, in either
            // direction, even when the uncorrected sensor points diagonally.
            dice_vec3_t tilted = still;
            for (int i = 1; i <= 12; ++i) {
                float angle = direction * i * 0.008f;
                tilted.x = still.x + sinf(angle);
                tilted.z = still.z + cosf(angle) - 1;
                samples_with_gyro(&t, tilted, (dice_vec3_t){0, -direction * 0.4f, 0}, 1);
            }
            assert(-direction * t.pose.x > 0.02f && fabsf(t.pose.y) < 0.005f);
            samples(&t, tilted, 115);
            assert(t.motion.phase == DICE_MOTION_ARMED);
            samples(&t, still, 115);
            assert(t.motion.phase == DICE_MOTION_ARMED && !t.pose.x && !t.pose.y && !random_words);
        }
    }
}

static void test_coast_and_resume(void)
{
    trace_t t;
    prepare(&t);
    samples(&t, (dice_vec3_t){0, -0.4f, 1}, 4);
    float moving_y = t.pose.y;
    samples(&t, flat, 1);
    assert(t.pose.y > moving_y && t.motion.velocity.y > 0 && !random_words);
    samples(&t, flat, 100);
    shake(&t, 1.0f);
    for (unsigned i = 0; i < 100 && t.motion.phase != DICE_MOTION_LANDING; ++i)
        samples(&t, flat, 1);
    assert(t.motion.phase == DICE_MOTION_LANDING);
    samples(&t, flat, 5);
    dice_pose_t previous = t.pose;
    samples(&t, (dice_vec3_t){0.9f, 0, 1}, 1);
    assert(t.motion.phase == DICE_MOTION_ROLLING);
    assert(fabsf(t.pose.x - previous.x) < 0.5f);
    samples(&t, (dice_vec3_t){-0.9f, 0, 1}, 4);
    samples(&t, flat, 100);
    assert_landed(&t);
    assert(random_words == 2);
}

static void test_vertical_toss(void)
{
    trace_t t;
    prepare(&t);
    // A table impact and its rebound have only one reversal.
    samples(&t, (dice_vec3_t){0, 0, 2.1f}, 3);
    samples(&t, (dice_vec3_t){0, 0, 0.2f}, 3);
    assert(t.pose.lift > 0.05f && !random_words);
    samples(&t, flat, 100);
    assert(!random_words);
    for (unsigned i = 0; i < 4; ++i) {
        samples(&t, (dice_vec3_t){0, 0, 0.15f}, 4);
        samples(&t, (dice_vec3_t){0, 0, 2.0f}, 4);
    }
    assert(random_words == 2 && t.motion.phase == DICE_MOTION_ROLLING);
    samples(&t, flat, 100);
    assert_landed(&t);
}

static void test_delayed_sample_during_landing(void)
{
    trace_t t;
    prepare(&t);
    shake(&t, 1.0f);

    // The worker timestamps a sample just before the UI ticks, then publishes
    // it after the UI has drained the FIFO. It arrives during the next drain.
    t.now += 125;
    assert(dice_motion_tick(&t.motion, &t.roll, t.now, &t.pose));
    assert(t.motion.phase == DICE_MOTION_LANDING);
    dice_motion_sample(&t.motion, &t.roll, t.now - 1, flat, (dice_vec3_t){0}, fixed_throw, &t.pose);
    assert(dice_motion_busy(&t.motion) && t.motion.phase == DICE_MOTION_LANDING);
    samples(&t, flat, 50);
    assert_landed(&t);
}

static unsigned rejected_calls, fault_rng_calls;
static uint32_t accepted_word;

static uint32_t fault_rng(void)
{
    // Also terminates the test promptly if the rejection loop loses its bound.
    assert(fault_rng_calls < DICE_RANDOM_ATTEMPTS + 1);
    ++fault_rng_calls;
    if (fault_rng_calls <= rejected_calls) return 0;
    if (fault_rng_calls == rejected_calls + 1) return accepted_word;
    return 0xacf71358u;
}

static void test_bounded_roll(void)
{
    for (unsigned kind = 0; kind < DICE_COUNT; ++kind) {
        dice_roll_t roll;
        dice_roll_init(&roll, &dice_catalog[kind]);
        uint32_t sides = roll.shape->outcome_count;
        uint32_t cutoff = (0u - sides) % sides;
        rejected_calls = fault_rng_calls = 0;
        accepted_word = sides + 1;
        assert(dice_roll_start(&roll, fault_rng));
        assert(fault_rng_calls == 2 && roll.outcome == 2);

        if (cutoff == 0) {
            // A zero is a fair, valid result for power-of-two dice.
            accepted_word = 0;
            fault_rng_calls = 0;
            assert(dice_roll_start(&roll, fault_rng) && roll.outcome == 1 && fault_rng_calls == 2);
            continue;
        }
        unsigned char saved[sizeof(roll)];
        memcpy(saved, &roll, sizeof(roll));
        rejected_calls = UINT32_MAX;
        fault_rng_calls = 0;
        assert(!dice_roll_start(&roll, fault_rng));
        assert(fault_rng_calls == DICE_RANDOM_ATTEMPTS && !memcmp(saved, &roll, sizeof(roll)));

        // A healthy word arriving on the last attempt still starts one toss
        // from the previous landing and uses exactly one more word for motion.
        dice_vec3_t landing = roll.landing;
        rejected_calls = DICE_RANDOM_ATTEMPTS - 1;
        fault_rng_calls = 0;
        accepted_word = cutoff;
        assert(dice_roll_start(&roll, fault_rng));
        assert(fault_rng_calls == DICE_RANDOM_ATTEMPTS + 1);
        assert(roll.outcome == cutoff % sides + 1 && roll.motion_bits == 0xacf71358u);
        assert(!memcmp(&roll.start, &landing, sizeof(landing)));
    }
}

static void test_repeated_rng_words(void)
{
    for (unsigned kind = 0; kind < DICE_COUNT; ++kind) {
        dice_roll_t roll;
        dice_roll_init(&roll, &dice_catalog[kind]);
        uint32_t sides = roll.shape->outcome_count;
        uint32_t word = sides + 1;
        assert(roll_from_words(&roll, (uint32_t[]){word, 0xc91a2b70u}, 2));
        assert(roll.outcome == 2);

        unsigned char saved[sizeof(roll)];
        memcpy(saved, &roll, sizeof(roll));
        const uint32_t stuck[] = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
        assert(!roll_from_words(&roll, stuck, 4));
        assert(!memcmp(saved, &roll, sizeof(roll)));
        if ((sides & (sides - 1)) == 0) {
            const uint32_t zeros[] = {0, 0, 0, 0};
            assert(!roll_from_words(&roll, zeros, 4));
            assert(!memcmp(saved, &roll, sizeof(roll)));
        }

        // Distinct raw words may legitimately select the same face again.
        // The confirmation word affects neither the result nor its variation.
        for (unsigned count = 3; count <= 4; ++count) {
            word += sides;
            uint32_t words[] = {word, word, word, word};
            words[count - 1] = 0; // A confirmation may be below the outcome cutoff.
            assert(roll_from_words(&roll, words, count));
            assert(roll.outcome == 2 && roll.motion_bits == word);
        }
        word += sides;
        assert(roll_from_words(&roll, (uint32_t[]){word, ~word}, 2));
        assert(roll.outcome == 2 && roll.motion_bits == ~word);
    }
}

static void test_failed_shake(void)
{
    trace_t t;
    prepare(&t);
    rejected_calls = fault_rng_calls = 0;
    accepted_word = 7; // A previous D6 result of two.
    assert(dice_roll_start(&t.roll, fault_rng) && t.roll.outcome == 2);
    t.pose = dice_roll_pose(&t.roll, DICE_ROLL_DURATION_MS);
    dice_pose_t resting = t.pose;
    unsigned char previous_roll[sizeof(t.roll)];
    memcpy(previous_roll, &t.roll, sizeof(t.roll));

    samples(&t, (dice_vec3_t){1, 0, 1}, 4);
    assert(t.motion.phase == DICE_MOTION_NUDGE && t.pose.x < 0);
    rejected_calls = UINT32_MAX;
    fault_rng_calls = 0;
    for (unsigned i = 0; i < 6 && t.motion.phase != DICE_MOTION_ROLL_FAILED; ++i) {
        t.now += SAMPLE_MS;
        assert(dice_motion_sample(&t.motion, &t.roll, t.now, (dice_vec3_t){-1, 0, 1},
                                  (dice_vec3_t){0}, fault_rng, &t.pose));
    }
    assert(t.motion.phase == DICE_MOTION_ROLL_FAILED && !dice_motion_busy(&t.motion));
    assert(!memcmp(&t.pose, &resting, sizeof(resting)));
    assert(fault_rng_calls == DICE_RANDOM_ATTEMPTS);

    // Quiet, subsequent shakes and a sensor outage leave the old face parked.
    for (unsigned i = 0; i < 130; ++i) {
        dice_vec3_t accel = flat;
        if (i >= 50) accel.x = (i / 4) % 2 ? 1 : -1;
        t.now += SAMPLE_MS;
        assert(!dice_motion_sample(&t.motion, &t.roll, t.now, accel, (dice_vec3_t){0}, fault_rng, &t.pose));
        assert(!dice_motion_tick(&t.motion, &t.roll, t.now, &t.pose));
        assert(!memcmp(&t.pose, &resting, sizeof(resting)));
    }
    t.now += 1500;
    assert(!dice_motion_tick(&t.motion, &t.roll, t.now, &t.pose));
    assert(t.motion.phase == DICE_MOTION_ROLL_FAILED && !dice_motion_busy(&t.motion));
    assert(fault_rng_calls == DICE_RANDOM_ATTEMPTS && !memcmp(&t.roll, previous_roll, sizeof(t.roll)));
    assert(!memcmp(&t.pose, &resting, sizeof(resting)));

    dice_motion_reset(&t.motion);
    samples(&t, flat, 40);
    assert(t.motion.phase == DICE_MOTION_ARMED);
    shake(&t, 1);
    samples(&t, flat, 100);
    assert_landed(&t);
    assert(random_words == 2);
}

int main(void)
{
    test_bounded_roll();
    test_repeated_rng_words();
    test_failed_shake();
    test_strength_and_landing();
    test_set_down();
    test_downhill_tray();
    test_flat_rotation_and_gentle_tilt();
    test_roll_direction();
    test_coast_and_resume();
    test_vertical_toss();
    test_delayed_sample_during_landing();
    puts("Tray motion passed: all shapes, downhill contact, rebounds, inertia, shake, vertical toss, single outcome, center landing, regrab, sensor loss and set-down");
}
