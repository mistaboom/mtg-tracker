/* Check dirty-rectangle updates against a fresh full-screen render at exactly
 * the same LVGL tick, including pressed controls and intermediate animation. */
static void compare_damage(void)
{
    static unsigned last_flush;
    static uint16_t partial[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    static uint16_t full[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    // An input/animation timer can move a page after the refresh timer ran
    // in this handler. Present its queued damage before comparing this tick.
    lv_display_refr_timer(lv_display_get_refr_timer(display));
    if (flush_count == last_flush) return;
    memcpy(partial, framebuffer, sizeof(partial));
    // Use the same strip renderer for the reference. This isolates damaged
    // regions from different rounding choices in LVGL's full-buffer renderer.
    lv_obj_invalidate(lv_display_get_layer_top(display));
    lv_display_refr_timer(lv_display_get_refr_timer(display));
    if (memcmp(partial, framebuffer, sizeof(partial))) {
        // Thin antialiased geometry can round differently at a strip boundary.
        // Check the same scene rendered without any strip boundary as well.
        lv_display_set_buffers(display, full, NULL, sizeof(full), LV_DISPLAY_RENDER_MODE_FULL);
        lv_obj_invalidate(lv_display_get_layer_top(display));
        lv_display_refr_timer(lv_display_get_refr_timer(display));
        lv_display_set_buffers(display, wire_frame, NULL, MTG_SCREEN_SIZE * 128 * sizeof(uint16_t),
                               LV_DISPLAY_RENDER_MODE_PARTIAL);
    }
    if (memcmp(partial, framebuffer, sizeof(partial))) {
        unsigned count = 0, first = 0;
        for (unsigned i = 0; i < MTG_SCREEN_SIZE * MTG_SCREEN_SIZE; ++i) {
            if (partial[i] == framebuffer[i]) continue;
            if (!count) first = i;
            ++count;
        }
        fprintf(stderr, "Frame mismatch during %s, tick %u, touch %d at %d,%d, "
                "%u pixels, first %u,%u partial=%04x full=%04x\n",
                audit_journey ? audit_journey : "boot", (unsigned)lv_tick_get(), touching,
                (int)finger.x, (int)finger.y, count, first % MTG_SCREEN_SIZE, first / MTG_SCREEN_SIZE,
                partial[first], framebuffer[first]);
        FILE *actual = fopen("matrix-partial.rgb565", "wb");
        FILE *expected = fopen("matrix-repaint.rgb565", "wb");
        if (actual) { fwrite(partial, sizeof(partial), 1, actual); fclose(actual); }
        if (expected) { fwrite(framebuffer, sizeof(partial), 1, expected); fclose(expected); }
        assert(false);
    }
    ++audited_frames;
    last_flush = flush_count;
    memcpy(framebuffer, partial, sizeof(partial));
}

static void check_scroll_strip(lv_event_t *event)
{
    // The display can gather a moving viewport only if the real LVGL flushes
    // cover it in consecutive strips of the requested width.
    const lv_area_t *strip = lv_event_get_param(event);
    int32_t *next_y = lv_event_get_user_data(event);
    assert(strip->x1 == last_region.x1 && strip->x2 == last_region.x2);
    assert(strip->y1 == *next_y && strip->y2 <= last_region.y2);
    *next_y = strip->y2 + 1;
}

static void audit_settings_controls(void)
{
    test_theme_families();
    press_side(1150);
    lv_obj_t *list = lv_obj_get_parent(button("Brightness"));
    lv_refr_now(display);
    unsigned before = region_requests;
    lv_obj_scroll_to_y(list, MTG_ROW_STEP / 2, LV_ANIM_OFF);
    assert_list_presented(list, before);
    int32_t next_y = last_region.y1;
    lv_display_add_event_cb(display, check_scroll_strip, LV_EVENT_FLUSH_START, &next_y);
    lv_refr_now(display);
    lv_display_remove_event_cb_with_user_data(display, check_scroll_strip, &next_y);
    assert(next_y == last_region.y2 + 1);
    lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
    press("Brightness");
    for (int x = 60; x <= 420; x += 15) tap(x, 248);
    settings_matrix_slider(device_settings_get().brightness);
    assert_settings_actions(false);
    press("Back");
    press("Brightness");
    tap(180, 248);
    test_settings_write_error = ESP_FAIL;
    press("Save");
    assert(label_on(settings_screen, "Could not save brightness"));
    test_settings_write_error = ESP_OK;
    press("Save");
    press("Done");
    assert(lv_screen_active() == play_screen);
}

static void audit_grouped_transfers(void)
{
    assert(device_group_create());
    transfer_pill_swipes();
    assert(device_group_forget());
}

static void test_graphics_matrix(void)
{
    const struct {
        const char *name;
        void (*visit)(void);
    } journeys[] = {
        {"quantity", test_quantity},
        {"section edit controls", test_section_edit_controls},
        {"stat flags", test_stat_flags},
        {"ability flags", test_ability_flags},
        {"hide name", test_hide_name},
        {"base editor", test_base_stats_editor},
        {"stat counter editor", test_stat_counter_editor},
        {"numbered abilities", test_numbered_abilities},
        {"section swipes", test_section_swipes},
        {"hidden sections", test_hidden_section_navigation},
        {"token and creature", test_paper_and_creature},
        {"Treasure and side button", test_treasure_and_side_button},
        {"interrupted page swipes", test_interrupted_page_swipes},
        {"transfer pill swipes", audit_grouped_transfers},
        {"Merfolk and D20", test_merfolk_d20_round_trip},
        {"wide values", test_catalog_name_and_wide_values},
        {"catalog keyboard", test_catalog_keyboard},
        {"settings, themes and brightness", audit_settings_controls},
    };
    for (size_t i = 0; i < sizeof(journeys) / sizeof(journeys[0]); ++i) {
        audit_journey = journeys[i].name;
        reboot();
        journeys[i].visit();
        assert(tracker_valid(&tracker.active));
    }
    audit_journey = "mixed touch and side key";
    reboot();
    soak_mode = true;
    input_seed = 43217;
    roll_seed = 991;
    soak(2500);
    printf("Compared %u partial frames with full renders through %zu journeys and 2500 mixed inputs.\n",
           audited_frames, sizeof(journeys) / sizeof(journeys[0]));
}
