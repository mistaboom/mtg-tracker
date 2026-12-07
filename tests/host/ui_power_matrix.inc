// Drive the real Settings pages and radio owner with pointer reports and
// one authenticated nearby peer. Protocol loss and eight seats live in the
// group simulator, so this journey checks what a person sees and can tap.
static void power_menu(void)
{
    lv_obj_scroll_to_view(button("Update"), LV_ANIM_OFF);
    step(100);
    press("Power");
    assert_settings_actions(false);
}

static void power_choice(const char *name)
{
    step(400); // A fresh decision after the preceding dialog.
    press(name);
}

// Check actual pixels in the entire rating gutter, including the empty
// slots. The silhouette is independent of text rendering and charge status.
static void check_rating(lv_obj_t *b, unsigned count, mtg_theme_id_t theme, bool selected)
{
    lv_refr_now(display);
    lv_area_t box;
    lv_obj_get_coords(b, &box);
    mtg_palette_t p = mtg_palette_for(theme);
    uint16_t ink = lv_color_to_u16(selected ? p.on_accent : p.text);
    uint16_t fill = lv_color_to_u16(selected ? p.accent : p.surface);
    assert(ink != fill);
    int top = box.y1 + (lv_area_get_height(&box) - 13) / 2;
    // The center stroke crosses the first pixel of each bolt. Check all
    // three positions even where a shorter strip allows wider text above.
    for (unsigned i = 0; i < 3; ++i)
        assert(framebuffer[(top + 6) * MTG_SCREEN_SIZE + box.x1 + 10 + 10 * i] == (i < count ? ink : fill));
    for (int y = -2; y < 15; ++y) {
        for (int x = 0; x < 10 * (int)(count ? count : 3); ++x) {
            static const char *const shape[] = {
                "....###.", "...###..", "..####..", "..####..", "..###...",
                "..######", "######..", "...###..", "..###...", "..###...",
                "..#.....", ".##.....", ".#......",
            };
            bool lit = (unsigned)x / 10 < count && x % 10 < 8 && y >= 0 && y < 13 && shape[y][x % 10] == '#';
            assert(framebuffer[(top + y) * MTG_SCREEN_SIZE + box.x1 + 10 + x] == (lit ? ink : fill));
        }
    }
    assert(lv_obj_get_child_count(b) == 2);
    for (unsigned i = 0; i < 2; ++i) {
        lv_obj_t *label = lv_obj_get_child(b, i);
        lv_area_t bounds;
        lv_obj_get_coords(label, &bounds);
        assert(bounds.x1 >= box.x1 + 10 + 10 * (count ? count : 3) && bounds.x1 + bounds.x2 == box.x1 + box.x2);
        assert(bounds.y1 >= box.y1 && bounds.y2 <= box.y2);
        assert(lv_obj_get_style_text_align(label, 0) == LV_TEXT_ALIGN_CENTER);
        lv_point_t size;
        lv_text_get_size(&size, lv_label_get_text(label), lv_obj_get_style_text_font(label, 0),
                         0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
        assert(size.x <= lv_obj_get_width(label) && size.y <= lv_obj_get_height(label));
    }
}

static void tap_rating(const char *text)
{
    lv_obj_t *b = button(text);
    assert(b);
    lv_point_t point = center(b);
    lv_area_t bounds;
    lv_obj_get_coords(b, &bounds);
    point.x = bounds.x1 + 13;
    assert(lv_indev_search_obj(settings_screen, &point) == b);
    tap(point.x, point.y);
}

static void power_row(const char *text, unsigned slot, bool selected, mtg_theme_id_t theme)
{
    lv_obj_t *b = button(text);
    assert(b);
    assert_settings_row(b);
    static const unsigned ratings[] = {3, 1, 3, 1, 2};
    check_rating(b, ratings[slot], theme, selected);
    assert(lv_obj_get_style_text_font(label_on(b, text), 0) == mtg_font_face(mtg_font_current(), 24));
    if (slot == 1) assert(label_on(b, "Tap to roll dice only."));
    assert(lv_obj_get_y(b) == (int)slot * MTG_ROW_STEP);
    assert(lv_obj_get_height(b) == MTG_ACTION_HEIGHT);
    mtg_palette_t p = mtg_palette_for(theme);
    assert(lv_color_eq(lv_obj_get_style_bg_color(b, 0), selected ? p.accent : p.surface));
    if (selected) assert(lv_color_eq(lv_obj_get_style_text_color(label_on(b, text), 0), p.on_accent));
}

static void power_ratings(void)
{
    static const char *const ordinary[] = {
        "Wireless radio  On", "Motion dice  On", "Eco brightness  Off",
        "Blackout Lotus  Off", "Screen timeout  None"
    };
    static const char *const saving[] = {
        "Wireless radio  Off", "Motion dice  Off", "Eco brightness  10%",
        "Blackout Lotus  On", "Screen timeout  2 min"
    };
    press_side(1150);
    for (unsigned font = 0; font < MTG_FONT_COUNT; ++font) {
        assert(device_settings_save_font(font));
        step(200);
        assert(mtg_font_current() == font);
        power_menu();
        unsigned writes = test_settings_commits;
        for (unsigned i = 0; i < 5; ++i) power_row(ordinary[i], i, false, MTG_THEME_DEFAULT);
        char file[64];
        snprintf(file, sizeof file, "power-ordinary-%u.ppm", font);
        manual_frame(file);
        tap_rating(ordinary[0]);
        tap_rating(ordinary[1]);
        tap_rating(ordinary[3]);
        if (font == MTG_FONT_DEFAULT) {
            simulated_battery = (battery_icon_t){BATTERY_CHARGING, 5};
            manual_frame("power-mixed-charging.ppm");
            simulated_battery = (battery_icon_t){0};
        }
        tap_rating(ordinary[2]);
        tap_rating(ordinary[4]);
        for (unsigned i = 0; i < 5; ++i) power_row(saving[i], i, true, MTG_THEME_BLACKOUT_LOTUS);
        snprintf(file, sizeof file, "power-saving-%u.ppm", font);
        manual_frame(file);
        press("Screen timeout  2 min");
        press("Screen timeout  5 min");
        power_row("Screen timeout  10 min", 4, true, MTG_THEME_BLACKOUT_LOTUS);
        press("Cancel");
        assert(test_settings_commits == writes && test_panel_brightness == 100);
    }
    power_menu();
    for (unsigned i = 0; i < 5; ++i) power_row(ordinary[i], i, false, MTG_THEME_DEFAULT);
    // A zero rating must leave the same centered layout and an empty gutter.
    for (int selected = 0; selected <= 1; ++selected) {
        lv_obj_t *zero = mtg_rated_value_row(settings_screen, "Motion dice", "Tap to roll dice only.",
            MTG_PAGE_INSET, MTG_PAGE_TITLE_BOTTOM, MTG_COUNT_WIDTH, MTG_ACTION_HEIGHT, selected, 0);
        check_rating(zero, 0, MTG_THEME_DEFAULT, selected);
        lv_obj_delete(zero);
    }
    test_settings_backend_reset();
    reboot();
}

static void power_theme_history(void)
{
    // Enter Blackout through the full picker, then leave it through Power.
    // Only committed choices count, including across restarts.
    mtg_theme_id_t grixis = theme_named("Grixis");
    press_side(1150);
    settings_matrix_candidate(MTG_FAMILY_GUILDS, theme_named("Izzet"));
    press("Save");
    settings_matrix_candidate(MTG_FAMILY_TRIOS, grixis);
    press("Save");
    settings_matrix_candidate(MTG_FAMILY_MONO, MTG_THEME_BLACKOUT_LOTUS);
    press("Save");
    reboot();
    press_side(1150);
    settings_matrix_candidate(MTG_FAMILY_MONO, theme_named("Island"));
    press("Cancel");
    press("Back");
    press("Back");
    power_menu();
    manual_copy("Off restores Grixis");
    manual_frame("power-theme-on.ppm");
    unsigned writes = test_settings_commits;
    press("Blackout Lotus  On");
    manual_copy("Using Grixis");
    power_row("Blackout Lotus  Off", 3, false, grixis);
    manual_frame("power-theme-off.ppm");
    press("Blackout Lotus  Off");
    manual_copy("Off restores Grixis");
    press("Blackout Lotus  On");
    press("Cancel");
    assert(test_settings_commits == writes && mtg_theme_current() == MTG_THEME_BLACKOUT_LOTUS);
    power_menu();
    press("Blackout Lotus  On");
    press("Save");
    assert(device_settings_get().theme_id == grixis && test_settings_commits == writes + 1);
    reboot();
    assert(mtg_theme_current() == grixis);
    press_side(1150);
    power_menu();
    manual_copy("Using Grixis");
    press("Blackout Lotus  Off");
    manual_copy("Off restores Grixis");
    press("Save");
    reboot();
    press_side(1150);
    power_menu();
    press("Blackout Lotus  On");
    manual_copy("Using Grixis");
    press("Save");
    assert(mtg_theme_current() == grixis);
    // Exercise every name in both captions with every font. Toggling
    // twice in the editor must restore the original palette without saving.
    power_menu();
    for (unsigned font = 0; font < MTG_FONT_COUNT; ++font) {
        assert(device_settings_save_font(font));
        for (unsigned theme = 0; theme < MTG_THEME_COUNT; ++theme) {
            if (theme == MTG_THEME_BLACKOUT_LOTUS) continue;
            assert(device_settings_save_theme(theme));
            step(100);
            unsigned before = test_settings_commits;
            char text[64];
            press("Blackout Lotus  Off");
            snprintf(text, sizeof text, "Off restores %s", mtg_theme_name(theme));
            manual_copy(text);
            power_row("Blackout Lotus  On", 3, true, MTG_THEME_BLACKOUT_LOTUS);
            press("Blackout Lotus  On");
            snprintf(text, sizeof text, "Using %s", mtg_theme_name(theme));
            manual_copy(text);
            power_row("Blackout Lotus  Off", 3, false, theme);
            assert(test_settings_commits == before);
        }
    }
    test_settings_backend_reset();
    reboot();
}

static void power_brightness_history(void)
{
    press_side(1150);
    press("Brightness");
    settings_matrix_slider(65);
    press("Save");
    power_menu();
    manual_copy("Using 65%");
    const char *steps[] = {"Eco brightness  Off", "Eco brightness  10%", "Eco brightness  20%"};
    for (unsigned i = 0; i < 3; ++i) {
        press(steps[i]);
        manual_copy("Off restores 65%");
        press("Save");
        assert(device_settings_get().brightness == 10 * (i + 1));
        power_menu();
    }
    reboot();
    press_side(1150);
    power_menu();
    manual_copy("Off restores 65%");
    manual_frame("power-eco-restore.ppm");
    press("Eco brightness  30%");
    manual_copy("Using 65%");
    assert(test_panel_brightness == 65);
    press("Cancel");
    assert(test_panel_brightness == 30);
    power_menu();
    press("Eco brightness  30%");
    press("Save");
    reboot();
    assert(device_settings_get().brightness == 65 && test_panel_brightness == 65);
    press_side(1150);
    power_menu();
    manual_copy("Using 65%");
    manual_frame("power-eco-restored.ppm");

    // The first level above the ceiling replaces 65. Saving the ceiling
    // itself and previewing a brighter level must both leave 31 intact.
    reboot();
    press_side(1150);
    press("Brightness");
    settings_matrix_slider(31);
    press("Save");
    press("Brightness");
    settings_matrix_slider(30);
    press("Save");
    press("Brightness");
    settings_matrix_slider(84);
    press("Cancel");
    reboot();
    press_side(1150);
    power_menu();
    manual_copy("Off restores 31%");
    press("Eco brightness  30%");
    assert(test_panel_brightness == 31);
    press("Save");
    assert(device_settings_get().brightness == 31);
    test_settings_backend_reset();
    reboot();
}

static void power_shortcuts(void)
{
    press_side(1150);
    press("Brightness");
    manual_copy("Above Eco range");
    manual_copy("Eco 10-30%");
    manual_frame("power-bright.ppm");
    settings_matrix_slider(31);
    manual_copy("Above Eco range");
    settings_matrix_slider(30);
    manual_copy("In Eco range");
    settings_matrix_slider(17);
    manual_frame("power-eco.ppm");
    press("Save");
    power_menu();
    unsigned writes = test_settings_commits;
    power_row("Wireless radio  On", 0, false, MTG_THEME_DEFAULT);
    power_row("Motion dice  On", 1, false, MTG_THEME_DEFAULT);
    power_row("Eco brightness  17%", 2, true, MTG_THEME_DEFAULT);
    power_row("Blackout Lotus  Off", 3, false, MTG_THEME_DEFAULT);
    power_row("Screen timeout  None", 4, false, MTG_THEME_DEFAULT);
    manual_frame("power-custom.ppm");
    press("Eco brightness  17%");
    assert(test_panel_brightness == 20);
    press("Eco brightness  20%");
    assert(test_panel_brightness == 30);
    press("Eco brightness  30%");
    assert(test_panel_brightness == 100);
    press("Eco brightness  Off");
    assert(test_panel_brightness == 10);
    press("Blackout Lotus  Off");
    press("Motion dice  On");
    press("Screen timeout  None");
    press("Screen timeout  2 min");
    press("Screen timeout  5 min");
    power_row("Screen timeout  10 min", 4, true, MTG_THEME_BLACKOUT_LOTUS);
    assert(lv_color_eq(lv_obj_get_style_bg_color(settings_screen, 0), lv_color_black()));
    assert(mtg_theme_current() == MTG_THEME_DEFAULT && test_settings_commits == writes);
    manual_frame("power-black.ppm");
    press("Screen timeout  10 min");
    press("Cancel");
    assert(test_panel_brightness == 17 && test_settings_commits == writes);
    assert(device_settings_save_brightness(71) && device_settings_save_theme(theme_named("Izzet")));
    step(120);
    power_menu();
    press("Eco brightness  Off");
    press("Blackout Lotus  Off");
    press("Motion dice  On");
    press("Screen timeout  None");
    test_settings_write_error = ESP_FAIL;
    press("Save");
    manual_copy("Could not save");
    manual_frame("power-error.ppm");
    power_choice("Back to Power");
    assert(!visible_copy(settings_screen, "Could not save"));
    power_row("Motion dice  Off", 1, true, MTG_THEME_BLACKOUT_LOTUS);
    assert(device_settings_get().motion && device_settings_get().brightness == 71);
    test_settings_write_error = ESP_OK;
    power_choice("Save");
    assert(button("Done") && !device_settings_get().motion && device_settings_get().timeout_minutes == 2);
    reboot();
    assert(mtg_theme_current() == MTG_THEME_BLACKOUT_LOTUS && test_panel_brightness == 10);
    press_side(1150);
    power_menu();
    power_row("Motion dice  Off", 1, true, MTG_THEME_BLACKOUT_LOTUS);
    manual_copy("Off restores Izzet");
    manual_copy("Off restores 71%");
    press("Eco brightness  10%");
    press("Eco brightness  20%");
    press("Eco brightness  30%");
    press("Blackout Lotus  On");
    press("Save");
    assert(test_panel_brightness == 71 && mtg_theme_current() == theme_named("Izzet"));
    power_menu();
    press("Wireless radio  On");
    update.view.busy = true;
    press("Save");
    step(250);
    assert(!button("Share and turn off") && device_wireless_enabled());
    manual_copy("Wireless stays on");
    manual_frame("power-wait.ppm");
    update.view.busy = false;
    step(500);
    assert(!device_wireless_enabled());
    assert(button("Wireless radio  Off") && button("Save"));
    test_settings_backend_reset();
    reboot();
}

static void check_local_off_frame(lv_event_t *event)
{
    unsigned *frames = lv_event_get_user_data(event);
    ++*frames;
    assert(button("Wireless radio  Off") && button("Save"));
}

static void power_quick_off(void)
{
    for (int drain = 0; drain < 2; ++drain) {
        test_settings_backend_reset();
        reboot();
        press_side(1150);
        power_menu();
        press("Wireless radio  On");
        // A real updater may take a service tick to acknowledge the stop.
        // Check every rendered frame so a transient dialog cannot pass.
        unsigned frames = 0;
        lv_display_add_event_cb(display, check_local_off_frame, LV_EVENT_RENDER_START, &frames);
        update.view.busy = drain;
        press("Save");
        assert(!device_settings_get().radio);
        if (drain) assert(device_wireless_enabled());
        update.view.busy = false;
        step(500);
        lv_display_remove_event_cb_with_user_data(display, check_local_off_frame, &frames);
        assert(frames && !device_wireless_enabled());
        assert(device_power_status().phase == POWER_COMPLETE);
        assert(lv_obj_has_state(button("Save"), LV_STATE_DISABLED));
    }
    test_settings_backend_reset();
    reboot();
}

static void power_enable(void)
{
    assert(device_settings_save(PREF_RADIO, 0));
    step(300);
    press_side(1150);
    lv_obj_scroll_to_view(button("Update"), LV_ANIM_OFF);
    step(100);
    int y = center(button("Power")).y;
    press("Power");
    press("Wireless radio  Off");
    test_settings_write_error = ESP_FAIL;
    press("Save");
    manual_copy("Could not save");
    power_choice("Back to Power");
    assert(button("Wireless radio  On") && !device_wireless_enabled());
    test_settings_write_error = ESP_OK;
    lv_point_t save = center(button("Save"));
    power_choice("Save");
    assert(button("Power") && button("Done") && !button("Save"));
    assert(center(button("Power")).y == y && device_wireless_enabled());
    assert(!lv_obj_has_state(button("Wi-Fi"), LV_STATE_DISABLED));
    tap(save.x, save.y);
    assert(lv_screen_active() == settings_screen && button("Power"));
    manual_frame("power-return.ppm");
    power_choice("Done");

    // A real driver error can arrive after the preference was committed.
    // A successful retry must not save again or initiate an update check.
    assert(device_settings_save(PREF_RADIO, 0));
    step(300);
    press_side(1150);
    power_menu();
    press("Wireless radio  Off");
    test_radio_starting = true;
    press("Save");
    unsigned writes = test_settings_commits;
    assert(device_settings_get().radio && !button("Done"));
    test_radio_starting = false;
    test_radio_failed = true;
    step(200);
    manual_copy("Wireless unavailable");
    manual_copy("Trying again automatically.");
    assert(button("Done"));
    manual_frame("power-start-error.ppm");
    test_radio_starting = true;
    test_radio_failed = false;
    step(200);
    manual_copy("Wireless unavailable");
    test_radio_starting = false;
    step(200);
    assert(button("Power") && button("Done") && test_settings_commits == writes && !update.checks);
    test_settings_backend_reset();
    reboot();
}

static void power_pair(ui_peer_t *other)
{
    tracker_group_t *g = &other->group;
    assert(device_group_create());
    group_io_t io = {.ctx = g, .send = test_radio_broadcast, .store = ui_peer_store};
    assert(group_init(g, 0x321abc, io, NULL, NULL, 0));
    test_radio_connect(g);
    group_discover(g, true);
    step(3000);
    assert(group_join(g, device_group()->saved.id));
    test_pair_guest(g);
    step(1200);
    const pair_status_t *pair = device_pair_status();
    assert(pair->state == PAIR_REQUEST && device_pair_decide(pair->generation, test_pair_code()));
    step(7000);
    assert(g->saved.id == device_group()->saved.id && device_pair_status()->state == PAIR_TRUSTED);
}

static void power_remote(tracker_group_t *g)
{
    press_side(1150);
    power_menu();
    manual_frame("power-editor.ppm");
    press("Screen timeout  None");
    assert_settings_actions(true);
    assert(group_save(g, PREF_TIMEOUT, 2));
    step(800);
    assert_settings_actions(false);
    press("Save");
    assert_settings_actions(false);
    assert(group_save(g, PREF_TIMEOUT, 0));
    step(800);
    assert_settings_actions(true);
    assert(button("Screen timeout  2 min"));
    receive_while_held(g, PREF_TIMEOUT, 2, "Cancel");
    assert(button("Done") && device_settings_get().timeout_minutes == 2);
    assert(group_save(g, PREF_TIMEOUT, 0));
    step(800);
    power_menu();
    press("Screen timeout  None");
    press("Eco brightness  Off");
    press("Blackout Lotus  Off");
    assert(group_save(g, PREF_BRIGHTNESS, 63) && group_save(g, PREF_THEME, theme_named("Izzet")));
    // The user presses On to select Off. A peer commits Off while the
    // finger is down. Releasing must not invert the unseen new value.
    lv_point_t held = center(button("Motion dice  On"));
    finger_down(held.x, held.y);
    assert(group_save(g, PREF_MOTION, 0) && group_save(g, PREF_FONT, MTG_FONT_MONOSPACE));
    step(1000);
    assert(!device_settings_get().motion);
    finger_up();
    step(100);
    assert(test_panel_brightness == 10 && mtg_font_current() == MTG_FONT_MONOSPACE);
    power_row("Motion dice  Off", 1, true, MTG_THEME_BLACKOUT_LOTUS);
    power_row("Blackout Lotus  On", 3, true, MTG_THEME_BLACKOUT_LOTUS);
    manual_copy("Off restores 63%");
    manual_copy("Off restores Izzet");
    manual_frame("power-incoming.ppm");
    press("Cancel");
    assert(test_panel_brightness == 63 && mtg_theme_current() == theme_named("Izzet"));
    assert(group_revision(device_group(), PREF_BRIGHTNESS)->writer == g->device);
    assert(!device_settings_get().timeout_minutes);
    // A received Blackout restores this tracker's last saved color theme.
    assert(group_save(g, PREF_THEME, MTG_THEME_BLACKOUT_LOTUS));
    step(800);
    power_menu();
    manual_copy("Off restores Izzet");
    press("Blackout Lotus  On");
    manual_copy("Using Izzet");
    press("Save");
    step(800);
    assert(mtg_theme_current() == theme_named("Izzet") && group_value(g, PREF_THEME) == theme_named("Izzet"));
    assert(group_save(g, PREF_FONT, MTG_FONT_DEFAULT) && group_save(g, PREF_THEME, MTG_THEME_DEFAULT));
    step(600);
}

static void power_local(tracker_group_t *g)
{
    open_wifi_settings();
    press("Disconnect");
    assert(!device_wifi_enabled() && device_wireless_enabled());
    press("Back");
    power_menu();
    unsigned writes = test_settings_commits;
    press("Motion dice  Off");
    press("Wireless radio  On");
    press("Save");
    manual_copy("Share this setting with the group");
    manual_frame("power-ask.ppm");
    power_choice("Cancel");
    assert(test_settings_commits == writes && device_settings_get().radio);
    assert(button("Motion dice  On") && button("Wireless radio  Off"));
    press("Save");
    power_choice("This tracker only");
    step(2300);
    assert(!device_wireless_enabled() && device_group()->saved.radio_local_off);
    assert(button("Wireless radio  Off") && button("Save"));
    assert(group_value(g, PREF_MOTION) && group_value(g, PREF_RADIO));
    assert(!group_revision(g, PREF_RADIO)->counter);
    reboot();
    assert(!device_wireless_enabled() && device_group()->saved.id == g->saved.id);
    press_side(1150);
    lv_obj_scroll_to_view(button("Update"), LV_ANIM_OFF);
    step(100);
    lv_obj_t *wifi = button("Wi-Fi");
    assert(lv_obj_has_state(wifi, LV_STATE_DISABLED) && label_on(wifi, "Battery saver"));
    installed("Version 42");
    manual_frame("power-disabled.ppm");
    press("Wi-Fi");
    lv_obj_send_event(wifi, LV_EVENT_CLICKED, NULL);
    assert(button("Done") && !button("Disconnect") && !device_wifi_scan());
    press("Groups");
    manual_copy("Wireless is off.");
    assert(!button("Forget") && !button("Join") && !button("Create"));
    manual_frame("power-groups.ppm");
    press("Open Power");
    power_row("Wireless radio  Off", 0, true, MTG_THEME_DEFAULT);
    manual_frame("power-local.ppm");
    press("Back");
    assert(button("Open Power"));
    press("Open Power");
    press("Wireless radio  Off");
    lv_point_t save = center(button("Save"));
    press("Save");
    assert(button("Forget") && button("Back") && !button("Open Power"));
    tap(save.x, save.y);
    assert(button("Forget") && !update.checks);
    manual_frame("power-return-groups.ppm");
    power_choice("Back");
    group_edit_t local = {PREF_RADIO, 0};
    assert(device_settings_save_edits(&local, 1, true));
    step(500);
    press("Update");
    manual_copy("Wireless is off.");
    assert(!update.checks && !button("Check again"));
    manual_frame("power-update.ppm");
    power_choice("Open Power");
    press("Wireless radio  Off");
    press("Save");
    assert(button("Check again") && !button("Open Power"));
    tap(save.x, save.y);
    step(600);
    assert(device_wireless_enabled() && !device_wifi_enabled());
    assert(!device_group()->saved.radio_local_off && !group_revision(device_group(), PREF_RADIO)->counter);

    assert(!update.checks && button("Check again"));
    manual_frame("power-return-update.ppm");
    power_choice("Back");
    assert(button("Power") && button("Done"));
    assert(!lv_obj_has_state(button("Wi-Fi"), LV_STATE_DISABLED));
    assert(group_save(g, PREF_BRIGHTNESS, 56));
    step(1000);
    assert(test_panel_brightness == 56 && device_group()->saved.id == g->saved.id);
}

static void power_delivery(tracker_group_t *g)
{
    // The paired peer was heard before departure. It stays in the denominator.
    step(1500);
    test_radio_disconnect();
    power_menu();
    press("Wireless radio  On");
    press("Save");
    power_choice("Share and turn off");
    step(1000);
    group_pref_t original = *group_revision(device_group(), PREF_RADIO);
    assert(original.human && !original.value && device_wireless_enabled());
    manual_frame("power-sharing.ppm");
    assert(!button("Back to Power") && !button("Back"));
    power_choice("Keep on");
    press("Motion dice  On");
    tap_rating("Wireless radio  On");
    manual_copy("Sharing radio off");
    manual_copy("0 of 1 confirmed saving");
    assert(group_radio_matches(device_group(), &original));
    step(13000);
    manual_copy("0 of 1 confirmed saving");
    manual_frame("power-partial.ppm");
    power_choice("Decide later");
    assert(device_wireless_enabled());
    assert(button("Motion dice  Off") && device_settings_get().motion);
    manual_copy("Tap for shutdown options");
    assert(!visible_copy(settings_screen, "confirmed saving"));
    power_choice("Cancel");
    power_menu();
    power_row("Wireless radio  On", 0, false, MTG_THEME_DEFAULT);
    manual_frame("power-pending.ppm");
    tap_rating("Wireless radio  On");
    power_choice("Retry 1");
    step(13000);
    assert(device_wireless_enabled() && group_revision(device_group(), PREF_RADIO)->counter == original.counter);
    power_choice("Finish on this tracker");
    step(500);
    assert(!device_wireless_enabled());
    manual_frame("power-finish.ppm");
    power_choice("Done");
    assert(!visible_copy(settings_screen, "confirmed saving"));
    press("Wireless radio  Off");
    press("Save");
    step(700);
    assert(device_wireless_enabled() && group_revision(device_group(), PREF_RADIO)->counter > original.counter);
    test_radio_connect(g);
    step(2000);
    assert(group_value(g, PREF_RADIO) && !update.checks);
    power_menu();
    press("Wireless radio  On");
    press("Save");
    power_choice("Share and turn off");
    for (unsigned i = 0; i < 60 && device_wireless_enabled(); ++i) {
        step(100);
        group_shutdown_tick(g, lv_tick_get(), false);
    }
    step(400);
    assert(!device_wireless_enabled() && !group_value(g, PREF_RADIO));
    manual_copy("1 of 1 confirmed saving");
    manual_frame("power-complete.ppm");
    // Membership survives radio shutdown. Hide the group action until
    // this tracker can contact its peers again.
    power_key_level = true;
    step(3100);
    assert(!find_button(lv_layer_sys(), "Shut Down All"));
    shutdown_tap("Cancel");
    power_key_level = false;
    step(100);
    assert(!shutdown_key_active() && !device_wireless_enabled());
}

static void power_incoming(tracker_group_t *g)
{
    power_choice("Done");
    assert(button("Power") && button("Done"));
    press("Done"); // A repeated tap on the count must not also close Settings.
    assert(lv_screen_active() == settings_screen);
    power_menu();
    press("Wireless radio  Off");
    press("Save");
    step(1500);
    assert(group_value(g, PREF_RADIO));
    power_menu();
    press("Eco brightness  Off");
    assert(test_panel_brightness == 10);
    // Only the ordinary snapshot travels. No coordinated receipt can arrive.
    assert(group_save(g, PREF_RADIO, 0));
    step(800);
    assert(device_wireless_enabled() && device_power_status().incoming);
    power_row("Wireless radio  On", 0, false, MTG_THEME_DEFAULT);
    manual_copy("Tap for shutdown options");
    press("Wireless radio  On");
    manual_copy("Waiting for confirmation");
    manual_frame("power-receiving.ppm");
    step(13000);
    manual_copy("Confirmation pending");
    manual_frame("power-uncertain.ppm");
    power_choice("Decide later");
    assert(test_panel_brightness == 10 && device_wireless_enabled());
    press("Wireless radio  On");
    power_choice("Keep on");
    // A second tap in the Keep on slot cannot commit the newly shown Save.
    press("Save");
    assert(group_radio_matches(device_group(), group_revision(g, PREF_RADIO)));
    power_choice("Save");
    step(1000);
    assert(device_settings_get().radio && group_value(g, PREF_RADIO));
    assert(device_settings_get().brightness == 10 && group_value(g, PREF_BRIGHTNESS) == 10);
    assert(!update.checks);
}

static void power_idle_review(tracker_group_t *g)
{
    assert(button("Power") && button("Done"));
    power_choice("Done");
    assert(lv_screen_active() == play_screen);
    assert(device_settings_save(PREF_TIMEOUT, 2));
    step(300);
    lv_tick_inc(120100);
    step(100);
    assert(group_save(g, PREF_RADIO, 0));
    group_shutdown_tick(g, lv_tick_get(), false);
    step(600);
    assert(lv_screen_active() == settings_screen);
    manual_copy("Waiting for confirmation");
    manual_frame("power-review.ppm");
    power_choice("Back to play");
    step(300);
    assert(lv_screen_active() == play_screen && device_wireless_enabled());
    step(13000); // A missing final receipt needs one new local decision.
    assert(lv_screen_active() == settings_screen);
    manual_copy("Confirmation pending");
    power_choice("Finish on this tracker");
    step(500);
    assert(!device_wireless_enabled());
    power_choice("Done");
    step(500);
    assert(lv_screen_active() == play_screen && !update.checks);
}

// Drive the real widget tree, debounced PWR input, group transport and a
// paired peer. A simulated shutdown leaves both models available to inspect.
static void hold_for_group(void)
{
    power_key_level = true;
    step(3100);
    assert(find_button(lv_layer_sys(), "Shut Down All"));
}

static void release_power(void)
{
    power_key_level = false;
    step(100);
}

static void group_off_frame(const char *name)
{
    lv_refr_now(display);
    screenshot_pixels(name, framebuffer);
}

static void power_off_group_journey(tracker_group_t *g)
{
    lv_obj_t *layer = lv_layer_sys();
    const group_pref_t radio = *group_revision(device_group(), PREF_RADIO);
    unsigned original = shutdown_requests;
    const char *release_hint = "You can release PWR now.\nThis tracker will shut down\nautomatically.";
    const char *farewell = "Thanks for playing!";
    assert(device_group_off_available());
    hold_for_group();
    group_off_frame("shutdown-choose.ppm");
    shutdown_tap("Shut Down All");
    assert(label_on(layer, release_hint));
    assert(group_power_off_status(device_group()).state == GROUP_SHUTDOWN_SENDING);
    assert(group_power_off_status(g).state == GROUP_SHUTDOWN_RECEIVING);
    group_off_frame("shutdown-all.ppm");
    step(400);
    shutdown_tap("Cancel");
    release_power();
    assert(!shutdown_key_active() && shutdown_requests == original);
    assert(group_power_off_status(g).state == GROUP_SHUTDOWN_IDLE);

    // Releasing PWR before lifting the finger from Cancel must never cut power.
    hold_for_group();
    lv_point_t p = center(find_button(layer, "Cancel"));
    finger_down(p.x, p.y);
    release_power();
    assert(shutdown_requests == original);
    finger_up();
    step(200);
    assert(!shutdown_key_active() && shutdown_requests == original);

    // Missing a button on the chooser while releasing PWR cannot authorize
    // either a local shutdown or a group shutdown.
    hold_for_group();
    finger_down(100, 100);
    release_power();
    finger_up();
    step(200);
    assert(!shutdown_key_active() && shutdown_requests == original);
    assert(group_power_off_status(g).state == GROUP_SHUTDOWN_IDLE);

    // Delivery can finish even with PWR still held. Its eventual release
    // must leave time to read the farewell and cancel the local power cut.
    hold_for_group();
    shutdown_tap("Shut Down All");
    for (unsigned i = 0; i < 55 && group_power_off_status(device_group()).state != GROUP_SHUTDOWN_DONE; ++i) {
        group_power_off_tick(g, lv_tick_get(), false, group_radio_nonce);
        step(100);
    }
    assert(group_power_off_status(g).state == GROUP_SHUTDOWN_DONE);
    assert(group_power_off_status(device_group()).state == GROUP_SHUTDOWN_DONE);
    assert(label_on(layer, "1 of 1 confirmed") && find_button(layer, "Cancel"));
    assert(shutdown_requests == original && !label_on(layer, farewell));
    group_off_frame("shutdown-held.ppm");
    release_power();
    assert(label_on(layer, farewell) && label_on(layer, "All trackers confirmed."));
    group_off_frame("shutdown-farewell.ppm");
    step(1450);
    p = center(find_button(layer, "Cancel"));
    finger_down(p.x, p.y);
    power_key_level = true;
    step(250);
    release_power(); // Cross the automatic cutoff while Cancel is down.
    assert(label_on(layer, farewell) && shutdown_requests == original);
    finger_up();
    step(2000);
    assert(!shutdown_key_active() && shutdown_requests == original);
    group_power_off_cancel(g);

    // A missing known member keeps this tracker on until an explicit choice.
    test_radio_disconnect();
    hold_for_group();
    shutdown_tap("Shut Down All");
    release_power();
    step(13000);
    assert(find_button(layer, "Retry") && find_button(layer, "Finish here"));
    assert(!label_on(layer, farewell) && !label_on(layer, "All trackers confirmed."));
    group_off_frame("shutdown-partial.ppm");
    shutdown_tap("Cancel");
    assert(!shutdown_key_active() && shutdown_requests == original);

    hold_for_group();
    shutdown_tap("Shut Down All");
    release_power();
    step(13000);
    shutdown_tap("Finish here");
    step(150);
    ++original;
    assert(shutdown_requests == original);
    step(2000);

    // A tap spanning PWR release selects the group. Retry reaches the
    // missing peer. Its busy report clears before the sender powers down.
    hold_for_group();
    p = center(find_button(layer, "Shut Down All"));
    finger_down(p.x, p.y);
    release_power();
    finger_up();
    step(13000);
    assert(find_button(layer, "Retry") && shutdown_requests == original);
    test_radio_connect(g);
    shutdown_tap("Retry");
    for (unsigned i = 0; i < 25; ++i) {
        step(100);
        group_power_off_tick(g, lv_tick_get(), true, group_radio_nonce);
    }
    assert(label_on(layer, "1 busy") && shutdown_requests == original);
    group_off_frame("shutdown-sending.ppm");
    for (unsigned i = 0; i < 120 && !label_on(layer, farewell); ++i) {
        group_power_off_tick(g, lv_tick_get(), false, group_radio_nonce);
        step(100);
    }
    assert(group_power_off_status(g).state == GROUP_SHUTDOWN_DONE);
    assert(label_on(layer, farewell) && label_on(layer, "All trackers confirmed."));
    step(1600);
    assert(label_on(layer, farewell) && shutdown_requests == original);
    step(300);
    ++original;
    assert(shutdown_requests == original);
    group_power_off_cancel(g);
    step(2000);
    assert(!shutdown_key_active() && group_radio_matches(device_group(), &radio));
    assert(device_wireless_enabled() && group_value(g, PREF_RADIO));

    // The same board can receive a fresh remote request. A blocked update
    // keeps its local controls available until it can safely acknowledge.
    assert(group_power_off_start(g, group_radio_nonce(), lv_tick_get()));
    update.view.busy = true;
    for (unsigned i = 0; i < 20; ++i) {
        group_power_off_tick(g, lv_tick_get(), false, group_radio_nonce);
        step(100);
    }
    assert(!shutdown_key_active() && shutdown_requests == original);
    assert(group_power_off_status(g).busy == 1);
    update.view.busy = false;
    power_ack = true;
    for (unsigned i = 0; i < 120 && shutdown_requests == original; ++i) {
        group_power_off_tick(g, lv_tick_get(), false, group_radio_nonce);
        step(100);
    }
    assert(shutdown_requests == original + 1);
    assert(group_power_off_status(g).confirmed == 1);
    // The simulated controller acknowledges but stays on. Its correction
    // must reach the sender before the sender would turn itself off.
    for (unsigned i = 0; i < 17; ++i) {
        group_power_off_tick(g, lv_tick_get(), false, group_radio_nonce);
        step(100);
    }
    assert(group_power_off_status(g).state == GROUP_SHUTDOWN_SENDING);
    assert(!group_power_off_status(g).confirmed && group_power_off_status(g).busy == 1);
    power_ack = false;
    group_power_off_cancel(g);
    step(2000);
    assert(!shutdown_key_active() && group_radio_matches(device_group(), &radio));
    assert(device_wireless_enabled());
}

static void test_power_matrix(void)
{
    power_ratings();
    power_theme_history();
    power_brightness_history();
    power_shortcuts();
    power_quick_off();
    power_enable();
    ui_peer_t other = {0};
    power_pair(&other);
    power_off_group_journey(&other.group);
    power_remote(&other.group);
    power_local(&other.group);
    power_delivery(&other.group);
    power_incoming(&other.group);
    power_idle_review(&other.group);
    test_radio_disconnect();
    puts("Power drafts, merged edits, shutdown scope, disabled menus, delivery and automatic return passed");
}
