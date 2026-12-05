// Included by ui_smoke.c so the matrix uses the real pointer, sensor, clock and app.
#include "dice_render.h"

static uint16_t matrix_strip[MTG_SCREEN_SIZE * 128];
static uint16_t matrix_before[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
static unsigned matrix_repaints, matrix_edges, matrix_landings, matrix_slide_frames;
static uint16_t matrix_tracker[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
static int matrix_rows;
static uint16_t matrix_full[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
static lv_obj_t *matrix_canvas;

static lv_area_t matrix_recent[64];
static unsigned matrix_flushes, matrix_edge_frames, matrix_edge_pixels;
static bool matrix_record_windows;

static void matrix_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *pixels)
{
    if (matrix_record_windows) matrix_recent[matrix_flushes++ % 64] = *area;
    flush(disp, area, pixels);
}

static void matrix_use_strips(void)
{
    lv_display_set_buffers(display, matrix_strip, NULL, MTG_SCREEN_SIZE * matrix_rows * sizeof(*matrix_strip),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
}

static void matrix_redraw_check(const char *stage)
{
    lv_timer_t *refresh = lv_display_get_refr_timer(display);
    lv_display_refr_timer(refresh);
    memcpy(matrix_before, framebuffer, sizeof(framebuffer));
    // Advance neither clock nor pose. The complete render is independent of all
    // previous damage rectangles and of the actual shape of the partial buffer.
    matrix_record_windows = false;
    lv_display_set_buffers(display, matrix_full, NULL, sizeof(matrix_full), LV_DISPLAY_RENDER_MODE_FULL);
    lv_obj_invalidate(lv_display_get_layer_top(display));
    lv_display_refr_timer(refresh);
    matrix_use_strips();
    if (memcmp(matrix_before, framebuffer, sizeof(framebuffer))) {
        // LVGL 9.6's software line rasterizer can cull a single antialiasing
        // sample just outside its integer stroke bounds. Accept an isolated
        // edge pixel only when an independent repaint at the *same pose and
        // clip* reproduces the exact observed RGB565 value from the scene.
        struct { unsigned index; lv_area_t clip; } edges[8];
        unsigned count = 0;
        for (unsigned i = 0; i < sizeof(framebuffer) / sizeof(*framebuffer); ++i) {
            uint16_t full = framebuffer[i], actual = matrix_before[i];
            if (actual == full) continue;
            lv_point_t point = {(int)(i % MTG_SCREEN_SIZE), (int)(i / MTG_SCREEN_SIZE)};
            const lv_area_t *clip = NULL;
            for (unsigned age = 0; age < LV_MIN(matrix_flushes, 64); ++age) {
                const lv_area_t *candidate = &matrix_recent[(matrix_flushes - 1 - age) % 64];
                if (point.x >= candidate->x1 && point.x <= candidate->x2 &&
                    point.y >= candidate->y1 && point.y <= candidate->y2) {
                    clip = candidate;
                    break;
                }
            }
            bool at_edge = clip && (point.x == clip->x1 || point.x == clip->x2 ||
                                    point.y == clip->y1 || point.y == clip->y2);
            bool subtle = abs((actual >> 11) - (full >> 11)) <= 3 &&
                          abs(((actual >> 5) & 63) - ((full >> 5) & 63)) <= 6 &&
                          abs((actual & 31) - (full & 31)) <= 3;
            if (!at_edge || !subtle || count == 8 ||
                (strcmp(stage, "airborne tap") && strcmp(stage, "rolling page reveal"))) {
                fprintf(stderr, "Dice %s, theme %s, (%d,%d): %04x vs %04x; last clip [%d,%d..%d,%d]\n",
                        stage, mtg_theme_name(mtg_theme_current()), point.x, point.y, actual, full,
                        clip ? clip->x1 : -1, clip ? clip->y1 : -1, clip ? clip->x2 : -1, clip ? clip->y2 : -1);
                assert(false);
            }
            edges[count].index = i;
            edges[count++].clip = *clip;
        }
        for (unsigned i = 0; i < count; ++i) {
            lv_obj_invalidate_area(lv_display_get_layer_top(display), &edges[i].clip);
            lv_display_refr_timer(refresh);
            unsigned p = edges[i].index;
            assert(framebuffer[p] == matrix_before[p]);
        }
        ++matrix_edge_frames;
        matrix_edge_pixels += count;
    }
    matrix_record_windows = true;
    ++matrix_repaints;
}

static void matrix_await_landing(void)
{
    // Moving frames are checked separately. Jump the same LVGL animation clock
    // so every possible landing can be exercised under every palette.
    lv_tick_inc(DICE_ROLL_DURATION_MS + 80);
    lv_timer_handler();
    step(60);
}

// Render the expected catalog face into a separate canvas. This bypasses the
// screen's selection, item pose, cached pixels, position and damage calculation.
static void matrix_check_face(const dice_shape_t *shape, unsigned face)
{
    static uint16_t artwork[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    const int floor_side = MTG_SCREEN_SIZE * 2 / 3;
    lv_canvas_set_buffer(matrix_canvas, artwork, floor_side, floor_side, LV_COLOR_FORMAT_RGB565);
    dice_roll_t expected;
    dice_roll_init(&expected, shape);
    supply_throw(shape->outcome_count, face, 0x8f3b5611u * face);
    assert(dice_roll_start(&expected, esp_random));
    dice_pose_t pose = dice_roll_pose(&expected, DICE_ROLL_DURATION_MS);
    assert(upper_mark(shape, &pose) == face);
    lv_layer_t layer;
    lv_canvas_init_layer(matrix_canvas, &layer);
    lv_area_t floor = {0, 0, floor_side - 1, floor_side - 1};
    mtg_draw_tray_floor(&layer, &floor);
    dice_render_draw(&layer, &floor, shape, &pose);
    lv_canvas_finish_layer(matrix_canvas, &layer);

    int start = (MTG_SCREEN_SIZE - floor_side) / 2;
    int inset = start + 4;
    unsigned marked = 0;
    for (int y = inset; y < MTG_SCREEN_SIZE - inset; ++y) {
        const uint16_t *row = &artwork[(y - start) * floor_side];
        for (int x = inset; x < MTG_SCREEN_SIZE - inset; ++x) {
            uint16_t color = row[x - start];
            if (framebuffer[y * MTG_SCREEN_SIZE + x] != color) {
                fprintf(stderr, "Landed %s %u, %s, (%d,%d): got %04x, expected %04x\n",
                        shape->label, face, mtg_theme_name(mtg_theme_current()), x, y,
                        framebuffer[y * MTG_SCREEN_SIZE + x], color);
                assert(false);
            }
            marked += color != row[(x - start) % 4];
        }
    }
    assert(marked > 500);
    ++matrix_landings;
}

// Inspect the parked piece before rolling again. This catches a stale theme
// in a cached card as well as fixed inks shared by both render paths.
static void matrix_check_piece_palette(const dice_shape_t *shape)
{
    mtg_palette_t p = mtg_palette();
    lv_obj_t *heading = dice_heading(shape->label);
    assert(lv_color_eq(lv_obj_get_style_text_color(heading, 0), p.text));
    assert(lv_color_eq(lv_obj_get_style_bg_color(heading, 0), p.tray_wall));
    uint16_t outline = lv_color_to_u16(p.accent), result = lv_color_to_u16(p.text);
    unsigned edge_pixels = 0, result_pixels = 0;
    for (int y = 140; y < 340; ++y) {
        for (int x = 140; x < 340; ++x) {
            uint16_t pixel = framebuffer[y * MTG_SCREEN_SIZE + x];
            edge_pixels += pixel == outline;
            // Lit inscriptions can round one RGB565 channel away at a slight angle.
            result_pixels += rgb565_distance(pixel, result) <= 2;
        }
    }
    assert(edge_pixels > 50 && result_pixels > 5);
    if (shape == &dice_catalog[DICE_D6]) {
        // The first-face landing exposes the lit top and the shaded front.
        // Sample their material clear of the numerals and outline.
        assert(tray_light(200, 215) > tray_light(208, 293));
    }
}

static void matrix_picker_step(int direction)
{
    unsigned from = picker_index();
    unsigned target = (unsigned)LV_CLAMP(0, (int)from + direction, DICE_COUNT - 1);
    int y = direction > 0 ? 405 : 75;
    finger_down(225, y);
    finger_move(226, y - direction * 112);
    assert_picker_divider(target != from);
    matrix_redraw_check("held picker seam");
    finger_move(222, y - direction * 304);
    assert_dice(dice_catalog[target].label);
    step(180);
    finger_up();
    step(650);
    assert(picker_index() == target);
    assert_picker_divider(false);
    matrix_redraw_check("settled picker seam");
    ++matrix_edges;
}

static void matrix_fail_and_recover(const dice_shape_t *shape)
{
    static uint16_t parked[200][200];
    copy_landed_art(parked);
    unsigned reads = (0u - shape->outcome_count) % shape->outcome_count ? DICE_RANDOM_ATTEMPTS : 4;
    for (unsigned by_shake = 0; by_shake < 2; ++by_shake) {
        rng_stuck = true;
        stuck_reads = 0;
        if (by_shake) {
            move_board(0, 0, 1, 700);
            shake_board(4);
            move_board(0, 0, 1, 600);
        } else {
            tap(240, 240);
        }
        assert_roll_failure(shape->label, reads, parked);
        matrix_redraw_check("failed roll footer");
        lv_obj_t *retry = button("Retry");
        mtg_palette_t p = mtg_palette();
        assert(lv_color_eq(lv_obj_get_style_text_color(label_on(dice_screen, "Couldn't roll"), 0), p.text));
        assert(lv_color_eq(lv_obj_get_style_bg_color(retry, 0), p.accent));
        assert(lv_color_eq(lv_obj_get_style_text_color(label_on(retry, "Retry"), 0), p.on_accent));
        press("Retry");
        assert_roll_failure(shape->label, 2 * reads, parked);
        rng_stuck = false;
        supply_throw(shape->outcome_count, 1, 0x8f3b5611u);
        press("Retry");
        assert(next_word == 3);
        matrix_await_landing();
        assert_label_shown(dice_screen, "Retry", false);
        matrix_redraw_check("recovered footer");
        matrix_check_face(shape, 1);
        copy_landed_art(parked);
    }
}

static void matrix_interrupt_roll(const dice_shape_t *shape)
{
    tap_roll(shape->outcome_count, shape->outcome_count);
    step(100);
    tap(240, 240); // The airborne die must leave the exhausted RNG source alone.
    finger_down(80, 238);
    finger_move(207, 241);
    assert(lv_obj_get_x(dice_screen) > 0);
    matrix_redraw_check("rolling page reveal");
    lv_indev_reset(touch, NULL);
    step(60);
    finger_up();
    assert(lv_obj_get_x(dice_screen) == 0 && imu.active);
    sampled_swipe((lv_point_t){82,238}, 344, 244);
    assert(lv_screen_active() == play_screen && !imu.active);
    // Cancel the forward reveal too, then re-enter with a coalesced move/release.
    finger_down(382, 203);
    finger_move(285, 200);
    assert(lv_obj_get_x(play_screen) < 0);
    lv_indev_reset(touch, NULL);
    step(60);
    finger_up();
    assert(lv_obj_get_x(play_screen) == 0 && !imu.active);
    sampled_swipe((lv_point_t){395,203}, 131, 205);
    assert_dice(shape->label);
    matrix_redraw_check("return to interrupted roll");
    matrix_check_face(shape, shape->outcome_count);
}

static void matrix_tilt_all_walls(void)
{
    static uint16_t settled[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    lv_refr_now(display);
    memcpy(settled, framebuffer, sizeof(settled));
    const lv_point_t directions[] = {{1, 0}, {-1, 0}, {0, -1}, {0, 1}};
    for (unsigned d = 0; d < 4; ++d) {
        lv_point_t dir = directions[d];
        bool entered_wall = false;
        // Sixty degrees gives even a narrow edge-on coin enough travel. The
        // gyro and gravity samples describe the same physical rotation.
        for (int segment = 0; segment < 2; ++segment) {
            bool rising = segment == 0;
            float rate = rising ? 0.8f : -0.8f;
            imu.gyro = (dice_vec3_t){-dir.y * rate, dir.x * rate, 0};
            for (int i = 1; i <= 65; ++i) {
                float angle = (rising ? i : 65 - i) * 0.016f;
                move_board(-dir.x * sinf(angle), -dir.y * sinf(angle), cosf(angle), 20);
                lv_refr_now(display);
                // The upright heading can occlude the last pixels on the right.
                // Verify motion beyond the 160 px floor edge in all four directions.
                if (wall_strip_changed(settled, dir, 172, 198)) entered_wall = true;
                assert(!wall_strip_changed(settled, dir, 202, 208));
            }
            imu.gyro = (dice_vec3_t){0};
            step(2000);
            matrix_redraw_check("tilt return");
            assert(!memcmp(settled, framebuffer, sizeof(settled)));
        }
        assert(entered_wall);
    }
}

static void matrix_page_trip(const dice_shape_t *shape)
{
    // Capture the settled source with the complete viewport render above. Each
    // translated row must be exactly the corresponding section of these pages.
    static uint16_t dice_view[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    memcpy(dice_view, framebuffer, sizeof(dice_view));
    pager_reference_t ref = {play_screen, dice_screen, matrix_tracker, dice_view, NULL, 0};
    lv_display_add_event_cb(display, compare_pager_frame, LV_EVENT_RENDER_READY, &ref);
    finger_down(72, 245);
    finger_move(184, 245);
    finger_move(332, 247);
    finger_up();
    step(220);
    assert(lv_screen_active() == play_screen && !imu.active);
    finger_down(398, 232);
    finger_move(278, 233);
    finger_move(121, 234);
    finger_up();
    step(220);
    assert_dice(shape->label);
    assert(imu.active && ref.frames >= 4);
    lv_display_remove_event_cb_with_user_data(display, compare_pager_frame, &ref);
    matrix_slide_frames += ref.frames;
}

static void matrix_count_event(lv_event_t *event)
{
    unsigned *count = lv_event_get_user_data(event);
    ++*count;
}

static void matrix_settle_contact(bool from_dice, bool commit, bool press_neighbor)
{
    if (from_dice && lv_screen_active() == play_screen)
        swipe_to_dice((lv_point_t){375, 125}, "Coin");
    else if (!from_dice && lv_screen_active() == dice_screen)
        sampled_swipe((lv_point_t){95, 125}, 350, 125);

    lv_obj_t *source = from_dice ? dice_screen : play_screen;
    lv_obj_t *neighbor = from_dice ? play_screen : dice_screen;
    assert(lv_screen_active() == source);
    int start = from_dice ? 86 : 394;
    int distance = commit ? 218 : 104;
    finger_down(start, 121);
    finger_move(start + (from_dice ? distance : -distance), 122);
    step(180); // Avoid a flick. Both pages remain under the finger until release.
    touching = false;
    lv_indev_read(touch); // Start the 150 ms settle without advancing the animation.
    assert(lv_screen_active() == source && page_slide_target() == (commit ? neighbor : source));

    lv_obj_t *page = press_neighbor ? neighbor : source;
    lv_obj_t *picker = lv_obj_get_child(dice_screen, 0);
    lv_obj_t *control = page == dice_screen ? lv_obj_get_child(picker, DICE_COIN)
                                            : lv_obj_get_child(play_screen, QUANTITY);
    lv_obj_update_layout(page);
    lv_area_t area;
    lv_obj_get_coords(control, &area);
    lv_point_t second = {(LV_MAX(0, area.x1) + LV_MIN(MTG_SCREEN_SIZE - 1, area.x2)) / 2,
                         area.y1 + lv_area_get_height(&area) / 4};
    assert(lv_indev_search_obj(page, &second) == control);
    lv_obj_t *overlay = lv_indev_search_obj(lv_display_get_layer_top(display), &second);
    assert(overlay && lv_obj_get_parent(overlay) == lv_display_get_layer_top(display));
    unsigned swallowed = 0, overlay_clicks = 0, leaked_presses = 0;
    lv_obj_add_event_cb(overlay, matrix_count_event, LV_EVENT_PRESSED, &swallowed);
    lv_obj_add_event_cb(overlay, matrix_count_event, LV_EVENT_CLICKED, &overlay_clicks);
    lv_obj_add_event_cb(control, matrix_count_event, LV_EVENT_PRESSED, &leaked_presses);

    int32_t count = tracker.active.quantity;
    assert(next_word == 3); // An accidental roll would exhaust the mock RNG.
    finger = second;
    touching = true;
    lv_indev_read(touch);
    assert(swallowed == 1);
    // Release one set of contacts immediately. Hold the rest across the exact
    // instant the overlay vanishes, then move and lift over the winning page.
    step(press_neighbor ? 250 : 10);
    if (press_neighbor) {
        finger.x += 3;
        lv_indev_read(touch);
    }
    touching = false;
    lv_indev_read(touch);
    step(200);
    assert(!overlay_clicks && !leaked_presses && tracker.active.quantity == count && next_word == 3);
    lv_obj_remove_event_cb_with_user_data(overlay, matrix_count_event, &swallowed);
    lv_obj_remove_event_cb_with_user_data(overlay, matrix_count_event, &overlay_clicks);
    lv_obj_remove_event_cb_with_user_data(control, matrix_count_event, &leaked_presses);

    assert(lv_screen_active() == (commit ? neighbor : source));
    if (lv_screen_active() == play_screen) {
        tap_panel(QUANTITY, 52, 28);
        assert(tracker.active.quantity == count + 1);
    } else {
        tap_roll(2, 2);
        matrix_await_landing();
        assert_dice("Coin");
        assert(next_word == 3);
    }
}

static void matrix_picker_rebounds(void)
{
    if (lv_screen_active() == play_screen) swipe_to_dice((lv_point_t){375, 125}, "Coin");
    lv_obj_t *picker = lv_obj_get_child(dice_screen, 0);
    int high = (DICE_COUNT - 1) * MTG_SCREEN_SIZE;
    for (int direction = -1; direction <= 1; direction += 2) {
        unsigned endpoint = direction < 0 ? DICE_COIN : DICE_D20;
        unsigned neighbor = direction < 0 ? DICE_D4 : DICE_D12;
        while (picker_index() != neighbor) pick_one(picker_index() < neighbor ? 1 : -1);
        // Fling from the adjacent card, then push outward again at the stop.
        for (unsigned contact = 0; contact < 2; ++contact) {
            release_flick(direction);
            for (unsigned t = 0; t < 1000; t += 10) {
                step(10);
                int y = lv_obj_get_scroll_y(picker);
                assert(y >= 0 && y <= high);
            }
            assert(!lv_obj_is_scrolling(picker) && picker_index() == endpoint);
            assert(lv_obj_get_scroll_y(picker) == (direction < 0 ? 0 : high));
            assert_picker_divider(false);
        }
        // The endpoint can roll on the next tap and can leave in the other direction.
        tap_roll(dice_catalog[endpoint].outcome_count, 1);
        matrix_await_landing();
        pick_one(-direction);
        assert(picker_index() == neighbor);
    }
    while (picker_index() != DICE_COIN) pick_one(-1);
    sampled_swipe((lv_point_t){95, 125}, 350, 125);
    assert(lv_screen_active() == play_screen);
    tracker_ui_reset();
    assert_fresh();
}

static void matrix_picker_frame_requests(void)
{
    lv_obj_t *picker = lv_obj_get_child(dice_screen, 0);
    lv_screen_load(dice_screen);
    int end = (DICE_COUNT - 1) * MTG_SCREEN_SIZE;
    for (int direction = 1; direction >= -1; direction -= 2) {
        for (int distance = 1; distance <= end; ++distance) {
            int target = direction > 0 ? distance : end - distance;
            unsigned before = frame_requests;
            lv_obj_scroll_to_y(picker, target, LV_ANIM_OFF);
            assert(lv_obj_get_scroll_y(picker) == target && frame_requests == before + 1);
        }
    }

    unsigned scrolls = 0, before = frame_requests;
    lv_obj_add_event_cb(picker, matrix_count_event, LV_EVENT_SCROLL, &scrolls);
    pick_one(1);
    pick_one(-1);
    lv_obj_remove_event_cb_with_user_data(picker, matrix_count_event, &scrolls);
    assert(scrolls > 10 && frame_requests == before + scrolls);
    assert(lv_obj_get_scroll_y(picker) == 0);

    before = frame_requests;
    tap_roll(2, 2);
    step(DICE_ROLL_DURATION_MS + 300);
    assert(frame_requests == before);

    lv_obj_scroll_to_y(picker, 120, LV_ANIM_OFF);
    before = frame_requests;
    lv_screen_load(play_screen); // The outgoing page snaps to Coin during unload.
    assert(lv_obj_get_scroll_y(picker) == 0 && frame_requests == before);
    lv_obj_scroll_to_y(picker, end, LV_ANIM_OFF);
    assert(lv_obj_get_scroll_y(picker) == end && frame_requests == before);
    lv_obj_scroll_to_y(picker, 0, LV_ANIM_OFF);
    assert(frame_requests == before);
}

static void matrix_quick_rolls(void)
{
    for (unsigned i = 0; i < DICE_COUNT; ++i) {
        const dice_shape_t *shape = &dice_catalog[i];
        unsigned face = shape->outcome_count;
        press_side(150);
        lv_obj_t *menu = lv_screen_active();
        assert(menu != dice_screen && !imu.active && host_entropy_active);
        assert(label_on(menu, "Quick roll") && button("Back"));
        for (unsigned k = 0; k < DICE_COUNT; ++k)
            assert_inside_display(button(dice_catalog[k].label));
        char value[12];
        snprintf(value, sizeof(value), "%u", face);
        for (unsigned n = 1; n <= 2; ++n) {
            supply_throw(face, face, 0x8f3b5611u * face);
            press(shape->label);
            assert(next_word == 3 && lv_screen_active() == menu && !imu.active);
            char heading[48];
            snprintf(heading, sizeof(heading), "%s   /   Roll %u", shape->label, n);
            assert(label_on(menu, heading));
            assert_inside_display(label_on(menu, i == DICE_COIN ? "Tails" : value));
        }
        if (i == DICE_COIN) {
            uint8_t font = mtg_font_current();
            assert(device_settings_save_font((font + 1) % MTG_FONT_COUNT));
            step(150);
            assert_current_family(label_on(menu, "Tails"));
            assert_current_family(label_on(menu, "Coin   /   Roll 2"));
            assert(device_settings_save_font(font));
            step(150);
        }
        if (i == DICE_D20 && !compare_swapped)
            screenshot_pixels("quick-roll.ppm", framebuffer);
        if (i % 2) press_side(150);
        else press("Back");
        assert_dice(shape->label);
        assert(imu.active && host_entropy_active);
        matrix_check_face(shape, face);
    }

    // A failed roll must not replace the successful selection on the tray.
    press_side(150);
    rng_stuck = true;
    stuck_reads = 0;
    press("Coin");
    assert(stuck_reads == 4 && label_on(lv_screen_active(), "Couldn't roll"));
    rng_stuck = false;
    press("Back");
    assert_dice("d20");
    matrix_check_face(&dice_catalog[DICE_D20], 20);
    press_side(150);
    supply_throw(2, 1, 0x8f3b5611u);
    press("Coin");
    assert(label_on(lv_screen_active(), "Heads"));
    press("Back");
    assert_dice("Coin");
    matrix_check_face(&dice_catalog[DICE_COIN], 1);
}

static void test_dice_matrix(void)
{
    for (unsigned cases = 0; cases < 8; ++cases)
        matrix_settle_contact((cases & 4) != 0, (cases & 2) != 0, (cases & 1) != 0);
    matrix_picker_rebounds();
    matrix_picker_frame_requests();
    matrix_record_windows = true;
    lv_display_set_flush_cb(display, matrix_flush);
    lv_display_add_event_cb(display, round_dice_test_area, LV_EVENT_INVALIDATE_AREA, NULL);
    matrix_canvas = lv_canvas_create(lv_display_get_layer_sys(display));
    lv_obj_set_hidden(matrix_canvas, true);
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "Coin");
    matrix_quick_rolls();
    for (mtg_theme_id_t theme = 0; theme < MTG_THEME_COUNT; ++theme) {
        matrix_rows = theme % 2 ? 36 : 128;
        matrix_use_strips();
        press_side(1150);
        assert(lv_screen_active() == settings_screen && !imu.active);
        assert(device_settings_save_theme(theme));
        press("Done");
        assert_dice("Coin");
        assert(mtg_theme_current() == theme && imu.active);
        swipe(100, 240, 340, 240);
        assert(lv_screen_active() == play_screen);
        lv_refr_now(display);
        memcpy(matrix_tracker, framebuffer, sizeof(matrix_tracker));
        swipe_to_dice((lv_point_t){385, 241}, "Coin");
        matrix_picker_step(-1); // Coin's upper stop.
        for (unsigned kind = 0; kind < DICE_COUNT; ++kind) {
            const dice_shape_t *shape = &dice_catalog[kind];
            if (kind) matrix_picker_step(1);
            assert_dice(shape->label);
            assert_wall_shades();
            matrix_check_piece_palette(shape);
            // Retry parked each piece on its first face under the previous theme.
            if (theme > 0) matrix_check_face(shape, 1);
            for (unsigned face = 1; face <= shape->outcome_count; ++face) {
                tap_roll(shape->outcome_count, face);
                if (face == 1) {
                    step(160 + kind * 32);
                    matrix_redraw_check("airborne tap");
                }
                matrix_await_landing();
                matrix_redraw_check("tap landing");
                matrix_check_face(shape, face);
                if (theme == MTG_THEME_DEFAULT) {
                    move_board(0, 0, 1, 700);
                    supply_throw(shape->outcome_count, face, 0x8f3b5611u * face);
                    shake_board(4);
                    move_board(0, 0, 1, 1800);
                    assert(next_word == 3);
                    matrix_redraw_check("shake landing");
                    matrix_check_face(shape, face);
                }
            }
            if (theme == MTG_THEME_DEFAULT) {
                // Four gradual gyro/accelerometer ramps must reach the respective
                // tray walls, leave the outermost band clear, and return level.
                swipe(82, 239, 346, 239);
                swipe_to_dice((lv_point_t){385, 241}, shape->label);
                move_board(0, 0, 1, 800);
                matrix_tilt_all_walls();
                matrix_interrupt_roll(shape);
            }
            matrix_fail_and_recover(shape);
            matrix_page_trip(shape);
        }
        matrix_picker_step(1); // d20's lower stop.
        for (unsigned kind = DICE_COUNT - 1; kind > 0; --kind) matrix_picker_step(-1);
    }
    assert(matrix_landings == DICE_COUNT + 2 + 62 * (MTG_THEME_COUNT + 1) + DICE_COUNT * 3 * MTG_THEME_COUNT);
    assert(matrix_edges == MTG_THEME_COUNT * DICE_COUNT * 2);
    printf("Dice matrix: %u palettes, %u independent landing images, %u picker contacts, "
           "%u whole-frame damage comparisons, %u translated page frames.\n",
           MTG_THEME_COUNT, matrix_landings, matrix_edges, matrix_repaints, matrix_slide_frames);
    printf("Dice partial clips: %u frames required same-clip replay for %u antialiased edge samples.\n",
           matrix_edge_frames, matrix_edge_pixels);
    lv_display_set_flush_cb(display, flush);
    lv_obj_delete(matrix_canvas);
}
