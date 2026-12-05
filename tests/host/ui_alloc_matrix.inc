#include "ui_alloc_faults.h"

typedef uint16_t alloc_frame_t[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];

static void alloc_compare_frame(alloc_frame_t expected, bool record)
{
    lv_refr_now(display);
    if (record) memcpy(expected, framebuffer, sizeof(framebuffer));
    else assert(!memcmp(expected, framebuffer, sizeof(framebuffer)));
}

static void alloc_assert_state(const tracker_record_t *saved)
{
    assert(tracker_valid(&tracker.active));
    assert(!memcmp(saved, &tracker.active, sizeof(*saved)));
}

static void alloc_check_die_canvases(bool cached)
{
    lv_obj_t *picker = lv_obj_get_child(dice_screen, 0);
    for (unsigned i = 0; i < DICE_COUNT; ++i) {
        lv_obj_t *card = lv_obj_get_child(picker, i);
        assert(card);
        assert(lv_obj_get_child_count_by_type(card, &lv_canvas_class) == (unsigned)cached);
    }
}

static void alloc_test_die_previews(void)
{
    alloc_frame_t (*frames)[2] = calloc(DICE_COUNT, sizeof(*frames));
    assert(frames);
    for (unsigned pass = 0; pass < 3; ++pass) {
        if (pass) ui_alloc_decline(pass == 1 ? UI_ALLOC_CANVAS : UI_ALLOC_CANVAS_CLEANUP, NULL, DICE_COUNT);
        reboot();
        assert(ui_alloc_declines_consumed());
        alloc_check_die_canvases(pass == 0);
        tap_panel(QUANTITY, 38, 40);
        tracker_record_t saved = tracker.active;
        assert(saved.quantity == 1);
        swipe_to_dice((lv_point_t){350, 245}, "Coin");
        for (unsigned i = 0; i < DICE_COUNT; ++i) {
            if (i) pick_one(1);
            assert_dice(dice_catalog[i].label);
            alloc_compare_frame(frames[i][0], pass == 0);
            tap_roll(dice_catalog[i].outcome_count, 2);
            step(DICE_ROLL_DURATION_MS + 180);
            alloc_compare_frame(frames[i][1], pass == 0);
            assert(memcmp(frames[i][0], frames[i][1], sizeof(framebuffer)));
        }
        swipe(140, 240, 350, 240);
        assert(lv_screen_active() == play_screen);
        alloc_assert_state(&saved);
    }
    free(frames);
    reboot();
    alloc_check_die_canvases(true);
}

static void alloc_test_slide_previews(void)
{
    static const ui_alloc_fault_t faults[] = {UI_ALLOC_PAGE_BUFFER, UI_ALLOC_CANVAS, UI_ALLOC_CANVAS_CLEANUP};
    static const int x[] = {315, 265, 170};
    alloc_frame_t *frames = calloc(3, sizeof(*frames));
    assert(frames);
    for (unsigned pass = 0; pass <= sizeof(faults) / sizeof(*faults); ++pass) {
        reboot();
        tap_panel(QUANTITY, 38, 40);
        tracker_record_t saved = tracker.active;
        assert(saved.quantity == 1);
        lv_obj_t *preview = lv_obj_get_child(lv_layer_top(), -1);
        assert(preview && !lv_obj_get_child_count(preview));
        unsigned draws = 0;
        lv_obj_add_event_cb(dice_screen, count_page_draw, LV_EVENT_DRAW_MAIN, &draws);
        if (pass) {
            ui_alloc_fault_t fault = faults[pass - 1];
            ui_alloc_decline(fault, fault == UI_ALLOC_PAGE_BUFFER ? NULL : preview, 1);
        }
        finger_down(390, 240);
        for (unsigned i = 0; i < sizeof(x) / sizeof(*x); ++i) {
            finger_move(x[i], 240);
            assert(lv_obj_get_x(play_screen) == x[i] - 390);
            alloc_compare_frame(frames[i], pass == 0);
        }
        assert(ui_alloc_declines_consumed());
        // A failed incoming allocation must still allow the outgoing capture.
        assert(lv_obj_get_child_count_by_type(preview, &lv_canvas_class) == (pass ? 1u : 2u));
        if (pass) assert(draws >= 3);
        else assert(draws == 1);
        finger_up();
        step(250);
        assert_dice("Coin");

        // The return gesture now has memory and can cache the tracker page.
        swipe(140, 240, 350, 240);
        assert(lv_screen_active() == play_screen);
        assert(lv_obj_get_child_count_by_type(preview, &lv_canvas_class) == 1);
        alloc_assert_state(&saved);
        lv_obj_remove_event_cb_with_user_data(dice_screen, count_page_draw, &draws);
    }
    free(frames);
}

static void alloc_test_number_pickers(void)
{
    static const ui_alloc_fault_t faults[] = {UI_ALLOC_PICKER_PAGE, UI_ALLOC_PICKER_CLEANUP};
    for (unsigned i = 0; i < sizeof(faults) / sizeof(*faults); ++i) {
        reboot();
        tap_panel(QUANTITY, 38, 40);
        tracker_record_t saved = tracker.active;
        press_edit(ABILITIES);
        assert(reach_suggestion("Absorb"));
        ui_alloc_decline(faults[i], play_screen, 1);
        press("Absorb");
        assert(ui_alloc_declines_consumed() && label_on(play_screen, "Unable to open number picker"));
        alloc_assert_state(&saved);
        press("Close");
        press("Absorb");
        tap(240, 140);
        press("Add");
        assert(button("Absorb 2") && tracker.active.used == 1);
        saved = tracker.active;

        uint32_t children = lv_obj_get_child_count(play_screen);
        ui_alloc_decline(faults[i], play_screen, 1);
        press("Absorb 2");
        assert(ui_alloc_declines_consumed() && button("Absorb 2") && !button("Save"));
        assert(children == lv_obj_get_child_count(play_screen));
        alloc_assert_state(&saved);
        press("Absorb 2");
        tap(240, 140);
        press("Cancel");
        alloc_assert_state(&saved);
        press("Absorb 2");
        tap(240, 140);
        press("Save");
        saved.markers[0].amount = 3;
        assert(button("Absorb 3"));
        alloc_assert_state(&saved);
    }
}

static void test_alloc_matrix(void)
{
    alloc_test_die_previews();
    alloc_test_slide_previews();
    alloc_test_number_pickers();
    puts("UI allocation recovery: 7 dice at rest and after rolling, 3 first-swipe failures, "
         "and 4 add/edit number-picker failures passed with recovery.");
}
