// Exercise the real button, NVS adapter, shared list and replacement flow.
static void quick_deploy(tracker_record_t r)
{
    tracker.active = r;
    assert(device_tracker_save(true));
    tracker_ui_refresh();
    step(100);
}

static void test_quick_matrix(void)
{
    quick_preset_t rows[QUICK_CHOICES], preset;
    tracker_record_t restored;
    tracker_record_t knight = {.name = "Human Knight", .mode = TRACK_CREATURE, .quantity = 6,
        .base_power = 2, .base_toughness = 2, .power_modifier = 3, .toughness_modifier = 3};
    assert(tracker_add_marker(&knight, "Trample", MARK_ABILITY));
    assert(tracker_add_marker(&knight, "Haste", MARK_ABILITY));
    assert(tracker_add_counters(&knight, "Trample", 2));
    assert(tracker_add_counters(&knight, "Shield", 1));
    quick_deploy(knight);
    press_side(180);
    assert_inside_display(label_on(quick_screen, "Quick Token"));
    assert(button("Reset") && button("2/2 Human Knight"));
    assert(!quick_history_choices(rows)); // Live suggestions do not consume history slots.
    press_side(180);
    assert(lv_screen_active() == play_screen && tracker.active.used == 4);
    reset_tracker();
    reboot();
    press_side(180);
    assert(button("2/2 Human Knight"));
    press("2/2 Human Knight");
    assert(lv_screen_active() == play_screen && tracker.active.quantity == 1 && tracker.active.used == 2);
    assert(tracker_total_power(&tracker.active) == 2 && tracker_total_toughness(&tracker.active) == 2);
    assert(tracker_find_marker(&tracker.active, "Trample", MARK_ABILITY) >= 0);
    assert(tracker_find_marker(&tracker.active, "Haste", MARK_ABILITY) >= 0);
    assert(!counter_available(&tracker.active, "Trample"));
    tracker_marker_t m = tracker.active.markers[0];
    tracker.active.markers[0] = tracker.active.markers[1];
    tracker.active.markers[1] = m;
    reset_tracker();
    assert(quick_history_choices(rows) == 1);

    quick_deploy((tracker_record_t){.name = "Treasure", .mode = TRACK_NONCREATURE, .quantity = 12});
    press_side(180);
    // A live theme change keeps single-line and two-line names in the same ink.
    mtg_theme_id_t original = mtg_theme_current();
    mtg_theme_id_t themes[] = {theme_named("Forest"), theme_named("Citrus")};
    lv_obj_t *treasure = label_on(quick_screen, "Treasure");
    lv_obj_t *name = label_on(quick_screen, "2/2 Human Knight");
    lv_obj_t *abilities = lv_obj_get_child(button("2/2 Human Knight"), 1);
    assert(treasure && name && abilities);
    for (unsigned i = 0; i < sizeof(themes) / sizeof(themes[0]); ++i) {
        mtg_theme_select(themes[i]);
        mtg_palette_t palette = mtg_palette();
        assert(lv_color_eq(lv_obj_get_style_text_color(treasure, 0), palette.text));
        assert(lv_color_eq(lv_obj_get_style_text_color(name, 0), palette.text));
        assert(lv_color_eq(lv_obj_get_style_text_color(abilities, 0), palette.action_ink));
    }
    mtg_theme_select(original);
    press("2/2 Human Knight");
    assert(button("Replace") && tracker.active.quantity == 12);
    press("Cancel");
    assert(button("Reset") && tracker.active.quantity == 12);
    press("2/2 Human Knight");
    press("Replace");
    assert(tracker.active.quantity == 1 && tracker.active.used == 2);
    assert(quick_history_choices(rows) == 2);
    press_side(180);
    press("Treasure");
    press("Replace");
    assert(tracker.active.mode == TRACK_NONCREATURE && tracker.active.quantity == 1);
    reset_tracker();

    tracker_record_t experience = {.name = "Experience", .mode = TRACK_NONCREATURE, .quantity = 11};
    quick_deploy(experience);
    test_settings_write_error = ESP_FAIL;
    press_side(180);
    press("Reset");
    assert(button("Close") && tracker.active.quantity == 11);
    test_settings_write_error = ESP_OK;
    press("Close");
    press("Reset");
    assert(quick_history_choices(rows) == 3);
    assert(quick_restore(&restored, &rows[0]) && !strcmp(restored.name, "Experience") && restored.quantity == 1);

    assert(tracker_add_numbered_ability(&knight, "Ward", 3));
    assert(quick_capture(&preset, &knight) && quick_restore(&restored, &preset));
    int ward = tracker_find_marker(&restored, "Ward", MARK_NUMBERED_ABILITY);
    assert(ward >= 0 && restored.markers[ward].amount == 3);
    --preset.size;
    assert(!quick_restore(&restored, &preset));

    for (int i = 0; i < 11; ++i) {
        knight.base_power = i;
        assert(quick_history_remember(&knight, NULL));
    }
    reboot();
    assert(quick_history_choices(rows) == QUICK_LIMIT);
    for (unsigned i = 0; i < QUICK_LIMIT; ++i)
        assert(quick_restore(&restored, &rows[i]) && restored.base_power == 10 - (int)i);
    press_side(180);
    assert(button("10/2 Human Knight") && !button("0/2 Human Knight"));
    screenshot_pixels("quick-history.ppm", framebuffer);
    lv_obj_t *list = lv_obj_get_parent(button("10/2 Human Knight"));
    lv_obj_scroll_to_y(list, 10000, LV_ANIM_OFF);
    step(100);
    assert(lv_obj_get_scroll_y(list) > 0);
    assert_footer_button("Reset");
    assert_footer_button("Cancel");
    press("1/2 Human Knight");
    assert(tracker.active.base_power == 1);
    assert(quick_history_choices(rows) == QUICK_LIMIT);
    assert(quick_restore(&restored, &rows[0]) && restored.base_power == 1);
    assert(quick_history_clear());
    assert(tracker.active.base_power == 1); // Clearing history leaves the current game alone.
    reboot();
    assert(!quick_history_choices(rows));
    puts("Quick Token: reset, reuse, replacement, counters, persistence, scrolling and clearing passed");
}
