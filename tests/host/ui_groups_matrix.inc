// The touch-driven tracker runs app_main. Two nearby peers run the same
// group engine, with the host radio delivering their actual wire frames.
typedef struct {
    tracker_group_t group;
    uint8_t flash[GROUP_STORE_MAX];
    size_t len;
    unsigned messages;
} ui_peer_t;

static bool ui_peer_store(void *ctx, const uint8_t *bytes, size_t len)
{
    ui_peer_t *peer = ctx;
    assert(len <= sizeof(peer->flash));
    memcpy(peer->flash, bytes, len);
    peer->len = len;
    return true;
}

enum { TEST_TOPIC = 17 };
static void check_test_message(uint16_t topic, const uint8_t *bytes, size_t len)
{
    assert(topic == TEST_TOPIC && len == 2 && bytes[0] == 42 && bytes[1] == 0);
}

static void peer_message(void *ctx, uint64_t from, uint16_t topic, const uint8_t *bytes, size_t len)
{
    if (topic == QUICK_TOPIC) return; // This peer only exercises generic messages.
    ui_peer_t *peer = ctx;
    assert(from == device_group()->device);
    check_test_message(topic, bytes, len);
    ++peer->messages;
}

static void board_message(void *ctx, uint64_t from, uint16_t topic, const uint8_t *bytes, size_t len)
{
    ui_peer_t *peer = ctx;
    assert(from == peer->group.device);
    check_test_message(topic, bytes, len);
    ++peer->messages;
}

static void groups_message(ui_peer_t *a, ui_peer_t *b)
{
    uint8_t bytes[] = {42, 0};
    unsigned commits = test_settings_commits;
    assert(device_group_send(TEST_TOPIC, bytes, sizeof(bytes)));
    assert(a->messages == 0 && b->messages == 1);
    device_group_listen(board_message, b);
    assert(group_send(&a->group, TEST_TOPIC, bytes, sizeof(bytes)));
    assert(group_send(&b->group, TEST_TOPIC, bytes, sizeof(bytes)));
    assert(b->messages == 1); // Both incoming frames are still queued.
    step(100);
    assert(b->messages == 2 && test_settings_commits == commits);
    device_group_listen(NULL, NULL);
    assert(group_send(&b->group, TEST_TOPIC, bytes, sizeof(bytes)));
    step(100);
    assert(b->messages == 2);
}

static void ui_peer_init(ui_peer_t *peer, uint64_t device, uint64_t table)
{
    group_io_t io = {.ctx = &peer->group, .send = test_radio_broadcast, .store = ui_peer_store,
                     .message = peer_message};
    assert(group_init(&peer->group, device, io, NULL, NULL, 0));
    assert(group_create(&peer->group, table, "Table"));
    test_radio_connect(&peer->group);
}

static void groups_menu(bool member)
{
    const char *actions[] = {"Create", "Join", "Forget"};
    // Back stays pinned while the three group actions share the scroll area.
    assert(lv_obj_get_child_count_by_type(settings_screen, &lv_button_class) == 1);
    assert(lv_obj_get_child_count_by_type(lv_obj_get_parent(button("Create")), &lv_button_class) == 3);
    for (unsigned i = 0; i < 3; ++i) {
        lv_obj_t *b = button(actions[i]);
        assert(b && lv_obj_has_state(b, LV_STATE_DISABLED) == (i == 2 ? !member : member));
        assert_inside_display(b);
        assert_settings_row(b);
    }
    settings_matrix_navigation("Groups", "Back");
}

// A peer commits while the finger is down. Releasing must never overwrite
// the received change when there is no longer anything to save.
static void receive_while_held(tracker_group_t *peer, uint16_t id, uint8_t value, const char *action)
{
    lv_point_t held = center(button(action));
    finger_down(held.x, held.y);
    assert(group_save(peer, id, value));
    step(250);
    assert(group_value(device_group(), id) == value);
    unsigned commits = test_settings_commits;
    finger_up();
    step(150);
    assert(test_settings_commits == commits);
    assert(group_revision(device_group(), id)->writer == peer->device);
}

static void receive_under_save(tracker_group_t *peer, uint16_t id, uint8_t value)
{
    receive_while_held(peer, id, value, "Save");
    assert_settings_actions(false);
}

static void groups_untouched(tracker_group_t *peer)
{
    press("Brightness");
    settings_matrix_slider(75);
    settings_matrix_slider(40); // Explicitly undid the draft.
    assert_settings_actions(false);
    receive_under_save(peer, PREF_BRIGHTNESS, 50);
    press("Back");
    assert(test_panel_brightness == 50 && label_on(button("Brightness"), "50%"));
    assert(group_save(peer, PREF_BRIGHTNESS, 40));
    step(250);

    open_theme_family(MTG_FAMILY_MONO);
    assert_preview(theme_named("Island")); // Automatic preview on entry.
    assert(group_save(peer, PREF_THEME, MTG_THEME_BLACKOUT_LOTUS));
    step(250);
    assert_preview(MTG_THEME_BLACKOUT_LOTUS);
    receive_under_save(peer, PREF_THEME, theme_named("Island"));
    assert_preview(theme_named("Island"));
    press("Back");
    press("Back");
    press("Back");
    assert(label_on(button("Theme"), "Island"));

    press("Font");
    assert(group_save(peer, PREF_FONT, MTG_FONT_CRIMSON_PRO));
    step(250);
    assert_font_choices(MTG_FONT_CRIMSON_PRO);
    assert_current_family(label_on(settings_screen, "Source typefaces"));
    receive_under_save(peer, PREF_FONT, MTG_FONT_MONOSPACE);
    press("Back");
    assert(label_on(button("Font"), mtg_font_name(MTG_FONT_MONOSPACE)));

    // An explicit choice survives receipt, refitting and a failed Save.
    press("Font");
    press(mtg_font_name(MTG_FONT_CRIMSON_PRO));
    assert(group_save(peer, PREF_FONT, MTG_FONT_MONASPACE_KRYPTON));
    step(250);
    assert_current_family(label_on(settings_screen, "Source typefaces"));
    assert_font_choices(MTG_FONT_CRIMSON_PRO);
    test_settings_write_error = ESP_FAIL;
    press("Save");
    assert_font_choices(MTG_FONT_CRIMSON_PRO);
    assert(device_settings_get().font_id == MTG_FONT_MONASPACE_KRYPTON);
    test_settings_write_error = ESP_OK;
    press("Save");
    step(250);
    assert(group_value(peer, PREF_FONT) == MTG_FONT_CRIMSON_PRO);
    assert(group_revision(peer, PREF_FONT)->writer == device_group()->device);
}

// Exercise the batch API independently of the Power page.
static void groups_batch(tracker_group_t *peer)
{
    device_settings_draft_t draft = {0};
    assert(device_draft_set(&draft, PREF_TIMEOUT, 2));
    assert(device_draft_set(&draft, PREF_TIMEOUT, 5));
    assert(!device_draft_set(&draft, PREF_TIMEOUT, 7));
    assert(device_draft_set(&draft, PREF_MOTION, 0));
    assert(device_draft_set(&draft, PREF_MOTION, 1)); // Undo before receipt.
    assert(device_draft_set(&draft, PREF_RADIO, 0));
    assert(draft.count == 2);
    assert(group_save(peer, PREF_MOTION, 0) && group_save(peer, PREF_TIMEOUT, 10));
    step(300);
    assert(!device_draft_value(&draft, PREF_MOTION));
    assert(device_draft_value(&draft, PREF_TIMEOUT) == 5);
    unsigned commits = test_settings_commits;
    test_settings_write_error = ESP_FAIL;
    assert(!device_draft_save(&draft, true) && draft.count == 2);
    assert(device_settings_get().radio && device_settings_get().timeout_minutes == 10);
    test_settings_write_error = ESP_OK;
    assert(device_draft_save(&draft, true) && !draft.count);
    // The fake NVS counts attempts, including the injected failure.
    assert(test_settings_commits == commits + 2 && !device_settings_get().radio);
    assert(group_value(device_group(), PREF_RADIO) == 1);
    assert(group_revision(device_group(), PREF_MOTION)->writer == peer->device);
    assert(device_draft_set(&draft, PREF_RADIO, 1) && device_draft_save(&draft, false));
    assert(!group_revision(device_group(), PREF_RADIO)->counter);
    step(300);
    assert(group_value(peer, PREF_TIMEOUT) == 5);
    assert(group_revision(peer, PREF_TIMEOUT)->writer == device_group()->device);
}

static void groups_remote_font(tracker_group_t *peer)
{
    press_edit(QUANTITY);
    press("G");
    assert(group_save(peer, PREF_FONT, MTG_FONT_MONASPACE_KRYPTON));
    step(250);
    assert(mtg_font_current() == MTG_FONT_MONASPACE_KRYPTON);
    assert(!strcmp(picker_heading(), "G"));
    assert_current_family(label_on(button("O"), "O"));

    // The guarded restart dialog can cover a partly typed name. Refit both
    // without accepting the prompt, closing it or clearing the underlying edit.
    stage_update(43);
    step(100);
    assert(group_save(peer, PREF_FONT, MTG_FONT_DEFAULT));
    step(250);
    assert(mtg_font_current() == MTG_FONT_DEFAULT && !update.choices);
    assert_current_family(label_on(lv_layer_top(), "Firmware ready"));
    update.view.state = UPDATE_IDLE;
    update.view.progress = -1;
    step(100);
    assert(!strcmp(picker_heading(), "G"));
    assert_current_family(label_on(button("O"), "O"));
    press("Cancel");
}

static void groups_previews(tracker_group_t *peer)
{
    unsigned commits = test_settings_commits;
    press("Brightness");
    settings_matrix_slider(71);
    step(3000);
    assert(test_panel_brightness == 71 && test_settings_commits == commits);
    assert(group_value(peer, PREF_BRIGHTNESS) == 40);
    // Matching the pinned preview while Save is held makes the form clean.
    // A subsequent peer change must leave our original preview available.
    assert_settings_actions(true);
    receive_under_save(peer, PREF_BRIGHTNESS, 71);
    assert(group_save(peer, PREF_BRIGHTNESS, 55));
    step(500);
    assert(device_settings_get().brightness == 55);
    assert_settings_actions(true);
    assert(test_panel_brightness == 71 && label_on(settings_screen, "71%"));
    press("Cancel");
    assert(test_panel_brightness == 55 && label_on(button("Brightness"), "55%"));

    press("Brightness");
    settings_matrix_slider(58);
    receive_while_held(peer, PREF_BRIGHTNESS, 58, "Cancel");
    assert(test_panel_brightness == 58 && label_on(button("Brightness"), "58%"));

    press("Brightness");
    settings_matrix_slider(64);
    assert(group_save(peer, PREF_BRIGHTNESS, 37));
    step(500);
    test_settings_write_error = ESP_FAIL;
    press("Save");
    step(3000);
    assert(group_value(peer, PREF_BRIGHTNESS) == 37);
    test_settings_write_error = ESP_OK;
    press("Save");
    step(500);
    assert(group_value(peer, PREF_BRIGHTNESS) == 64);

    mtg_theme_id_t draft = theme_named("Izzet"), remote = theme_named("Boros");
    commits = test_settings_commits;
    settings_matrix_candidate(MTG_FAMILY_GUILDS, draft);
    step(3000);
    assert(test_settings_commits == commits && group_value(peer, PREF_THEME) == theme_named("Island"));
    assert(group_save(peer, PREF_THEME, remote));
    step(500);
    assert_preview(draft);
    assert(mtg_theme_current() == remote);
    press("Cancel");
    assert(mtg_theme_current() == remote && button(mtg_theme_name(remote)));
    open_theme_row(draft);
    press("Save");
    step(500);
    assert(group_value(peer, PREF_THEME) == draft);
}

static void groups_recolor_swipe(tracker_group_t *peer)
{
    // Use dirty rectangles so a full-screen refresh cannot mask missing
    // invalidation of the inactive neighbor while the finger stays still.
    static uint16_t strip[MTG_SCREEN_SIZE * 36];
    lv_display_set_buffers(display, strip, NULL, sizeof(strip), LV_DISPLAY_RENDER_MODE_PARTIAL);
    unsigned draws = 0;
    lv_obj_add_event_cb(dice_screen, count_page_draw, LV_EVENT_DRAW_MAIN, &draws);
    finger_down(390, 240);
    finger_move(315, 240);
    finger_move(145, 240);
    int x = lv_obj_get_x(dice_screen);
    assert(draws == 1 && x > 0 && x < MTG_SCREEN_SIZE); // Stationary neighbor cached.
    assert(group_save(peer, PREF_THEME, theme_named("Forest")));
    step(500);
    assert(mtg_theme_current() == theme_named("Forest") && lv_obj_get_x(dice_screen) == x);

    // Compare every visible Dice pixel from the held transition against
    // the same pixels on the freshly rendered destination after release.
    uint16_t *held = malloc(sizeof(framebuffer));
    assert(held);
    memcpy(held, framebuffer, sizeof(framebuffer));
    finger_up();
    step(250);
    assert_dice("Coin");
    for (int y = 0; y < MTG_SCREEN_SIZE; ++y) {
        int row = y * MTG_SCREEN_SIZE;
        assert(!memcmp(held + row + x, framebuffer + row, (MTG_SCREEN_SIZE - x) * sizeof(*held)));
    }
    free(held);
    lv_obj_remove_event_cb_with_user_data(dice_screen, count_page_draw, &draws);
    lv_display_set_buffers(display, framebuffer, NULL, sizeof(framebuffer), LV_DISPLAY_RENDER_MODE_FULL);
}

static void groups_gameplay(tracker_group_t *peer)
{
    // An incoming palette change during a roll must preserve the chosen
    // face and tracker count. Inspect the actual rendered result.
    tap_panel(QUANTITY, 40, 35);
    assert(tracker.active.quantity == 1);
    groups_recolor_swipe(peer);
    pick_one(1);
    pick_one(1);
    assert(!host_entropy_active); // The active radio supplies entropy.
    supply_throw(6, 5, 0x19417712);
    tap(240, 240);
    assert(next_word == 3);
    assert(group_save(peer, PREF_THEME, theme_named("Island")));
    step(DICE_ROLL_DURATION_MS + 200);
    assert(mtg_theme_current() == theme_named("Island"));
    assert_dice("d6");
    assert(rendered_d6_number() == 5);
    swipe(75, 240, 340, 240);
    assert(lv_screen_active() == play_screen && tracker.active.quantity == 1);
}

static void groups_migrate(void)
{
    nvs_handle_t h;
    assert(nvs_open("mtg_settings", NVS_READWRITE, &h) == ESP_OK);
    assert(nvs_set_u8(h, "theme", theme_named("Izzet")) == ESP_OK);
    assert(nvs_set_u8(h, "brightness", 36) == ESP_OK && nvs_commit(h) == ESP_OK);
    nvs_close(h);
    unsigned commits = test_settings_commits;
    reboot();
    assert(test_settings_commits == commits);
    assert(mtg_theme_current() == theme_named("Izzet") && test_panel_brightness == 36);
    press_side(1150);
    assert(lv_obj_get_child_count_by_type(lv_obj_get_parent(button("Brightness")), &lv_button_class) == 8);
    assert(button("Wi-Fi") && button("Font") && button("Power") && button("Update"));
    assert(button("Theme") && button("Brightness") && button("Done"));
    assert(label_on(button("Groups"), "Standalone"));
    assert_inside_display(button("Groups"));
    press("Groups");
    groups_menu(false);
    press("Create");
    uint64_t created = device_group()->saved.id;
    assert(created && label_on(settings_screen, "Member of Izzet"));
    assert(test_settings_commits == commits + 1);
    groups_menu(true);
    reboot();
    assert(device_group()->saved.id == created && test_settings_commits == commits + 1);
    assert(mtg_theme_current() == theme_named("Izzet") && test_panel_brightness == 36);

    // On an unreadable boot the fallback must never replace the actual
    // membership or unrelated theme. Retry the same edit after recovery.
    uint64_t clock = device_group()->saved.clock;
    test_settings_read_error = ESP_FAIL;
    reboot();
    assert(!device_group_storage_ok());
    press_side(1150);
    press("Brightness");
    settings_matrix_slider(52);
    press("Save");
    assert(test_settings_commits == commits + 1 && button("Save"));
    test_settings_read_error = ESP_OK;
    press("Save");
    assert(device_group_storage_ok() && test_settings_commits == commits + 2);
    reboot();
    assert(device_group()->saved.id == created && device_group()->saved.clock > clock);
    assert(mtg_theme_current() == theme_named("Izzet") && test_panel_brightness == 52);
    press_side(1150);
    assert(label_on(button("Groups"), "Izzet"));
}

// Match the board's wide partial updates. Keep the accumulated pixels as
// displayed, without invalidating the screen to hide any missing damage.
static void groups_partial_display(void)
{
    lv_display_set_buffers(display, wire_frame, NULL, MTG_SCREEN_SIZE * 36 * sizeof(uint16_t),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_add_event_cb(display, round_dice_test_area, LV_EVENT_INVALIDATE_AREA, NULL);
}

static void groups_from_side_dialog(void)
{
    static uint16_t dialog[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    static uint16_t menu[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    static uint16_t transfers[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    groups_partial_display();
    press_side(150);
    assert(lv_screen_active() == quick_screen && button("Reset") && !button("Transfers"));
    memcpy(dialog, framebuffer, sizeof(dialog));
    press_side(1150);
    press("Groups");
    press("Create");
    assert(device_group()->saved.id);
    press("Back");
    assert(lv_screen_active() == settings_screen && button("Done"));
    assert(label_on(button("Groups"), device_group()->saved.name));
    memcpy(menu, framebuffer, sizeof(menu));
    screenshot_pixels("groups-side-settings.ppm", menu);
    press("Done");
    assert(lv_screen_active() == quick_screen && !memcmp(dialog, framebuffer, sizeof(dialog)));
    press("Cancel");
    swipe_to_transfers();
    assert(lv_screen_active() == transfer_screen && button("Send"));
    memcpy(transfers, framebuffer, sizeof(transfers));
    swipe_from_transfers();

    // Compare against independently constructed screens after a cold boot
    // with the same saved membership, opening Settings directly from Play.
    reboot();
    groups_partial_display();
    press_side(1150);
    assert(lv_screen_active() == settings_screen && !memcmp(menu, framebuffer, sizeof(menu)));
    press("Done");
    assert(lv_screen_active() == play_screen);
    press_side(150);
    assert(!memcmp(dialog, framebuffer, sizeof(dialog)));
    press("Cancel");
    swipe_to_transfers();
    assert(!memcmp(transfers, framebuffer, sizeof(transfers)));
    swipe_from_transfers();
    test_settings_backend_reset();
    reboot();
}

static void groups_wake_after_change(tracker_group_t *trusted)
{
    wifi_network_t ap = {.ssid = "Table", .bssid = {2,0,0,1,2,3}, .channel = 11};
    const char *first = "First fixture", *next = "Changed fixture";
    test_pair_network(&ap, first);
    step(3500);
    assert(test_wifi_matches(first));
    test_radio_disconnect();
    ap.channel = 1;
    test_pair_network(&ap, next);
    reboot();
    assert(test_wifi_matches(first));
    press_side(1150);
    open_wifi_settings();
    test_radio_connect(trusted);
    step(4000);
    assert(test_wifi_matches(next) && device_wifi_saved()->channel == 1);
    test_wifi_finish(NET_ONLINE);
    step(120);
    assert(label_on(settings_screen, ap.ssid) && label_on(settings_screen, "IP 192.0.2.8   Channel 1"));
    assert(!label_on(settings_screen, next));
    press("Back");
    press("Done");
}

// Drive an already-open menu through the real paired transport. The peer
// chooses the active payload, while the board owns rendering and selection.
static void groups_live_shortcut(tracker_group_t *peer)
{
    peer->io.authenticated_extra = QUICK_TOPIC;
    tracker_record_t r = {.name = "Merfolk", .mode = TRACK_CREATURE, .base_power = 1,
                          .base_toughness = 1, .quantity = 7, .power_modifier = 5, .toughness_modifier = 5};
    quick_preset_t preset;
    uint8_t frame[GROUP_MESSAGE_MAX] = {1, 1}; // Version, live, clear epoch zero, sample, preset.
    press_side(180);
    for (unsigned sample = 1; sample <= 3; ++sample) {
        if (sample == 2) assert(tracker_add_marker(&r, "Hexproof", MARK_ABILITY));
        if (sample == 3) assert(tracker_add_marker(&r, "Flying", MARK_ABILITY));
        assert(quick_capture(&preset, &r));
        frame[10] = sample;
        memcpy(frame + 14, preset.data, preset.size);
        assert(group_send(peer, QUICK_TOPIC, frame, 14 + preset.size));
        step(500);
        if (sample == 1) assert(button("1/1 Merfolk") && !button("Hexproof"));
        if (sample == 2) {
            assert(button("Hexproof") == button("1/1 Merfolk"));
            press("1/1 Merfolk");
            assert(lv_screen_active() == play_screen);
        }
    }
    assert(!strcmp(tracker.active.name, "Merfolk") && tracker.active.quantity == 1);
    assert(tracker_total_power(&tracker.active) == 1 && tracker.active.used == 1);
    assert(tracker_find_marker(&tracker.active, "Hexproof", MARK_ABILITY) >= 0);
    reset_tracker();
}

static void test_groups_matrix(void)
{
    assert_fresh();
    groups_from_side_dialog();
    groups_migrate();
    uint64_t created = device_group()->saved.id;
    press("Groups");
    test_settings_write_error = ESP_FAIL;
    press("Forget");
    press("Cancel");
    press("Forget");
    press("Forget");
    assert(device_group()->saved.id == created);
    test_settings_write_error = ESP_OK;
    step(400);
    press("Forget");
    groups_menu(false);
    assert(!group_active(device_group()));

    press("Join");
    assert(label_on(settings_screen, "Nearby groups"));
    settings_matrix_navigation("Nearby groups", "Back");
    assert(label_on(settings_screen, "Searching for groups..."));
    press("Back");
    assert(!group_active(device_group()));
    press("Join");
    ui_peer_t a = {0}, b = {0};
    ui_peer_init(&a, 0x123456, UINT64_C(0xABCD1234ABCD1234));
    ui_peer_init(&b, 0x234567, UINT64_C(0xABCD5678ABCD1234));
    test_pair_host(&b.group);
    assert(group_save(&b.group, PREF_THEME, theme_named("Island")));
    assert(group_save(&b.group, PREF_BRIGHTNESS, 40));
    step(500);
    const char *first = "ABCD1234ABCD1234", *second = "ABCD5678ABCD1234";
    assert(button(first) && button(second) && button(first) != button(second));
    assert(label_on(button(first), "Table") && label_on(button(second), "Table"));
    assert_inside_display(button(first));
    assert_inside_display(button(second));
    assert_settings_row(button(first));
    test_settings_write_error = ESP_FAIL;
    press(first);
    test_settings_write_error = ESP_OK;
    lv_obj_t *error = label_on(settings_screen, "Group unavailable. Try again");
    assert(error && button(first));
    lv_area_t notice, results;
    lv_obj_get_coords(error, &notice);
    lv_obj_get_coords(lv_obj_get_parent(button(first)), &results);
    assert(notice.y2 < results.y1);

    // Let both rows expire under a held finger. When only the second table
    // returns it takes the first free slot. Release must not select it.
    lv_point_t held = center(button(first));
    finger_down(held.x, held.y);
    test_radio_disconnect();
    step(10000);
    test_radio_connect(&b.group);
    step(3000);
    finger_up();
    assert(device_group()->discovering && !device_group()->saved.joining);
    assert(!button(first) && button(second));

    // Lose the selected peer after discovery and reboot while waiting.
    test_radio_disconnect();
    press(second);
    assert(label_on(settings_screen, "Joining Table"));
    groups_menu(true);
    reboot();
    assert(device_group()->saved.joining == b.group.saved.id);
    press_side(1150);
    press("Groups");
    test_radio_connect(&a.group);
    test_radio_connect(&b.group);
    step(3000);
    const pair_status_t *join = device_pair_status();
    assert(join->state == PAIR_COMPARE && strlen(join->code) == 8 && label_on(settings_screen, join->code));
    assert(test_pair_approve(NULL));
    step(1200);
    assert(!device_group()->saved.id && !device_wifi_saved());
    assert(join->state == PAIR_DENIED && label_on(settings_screen, "Join denied. Forget to try again"));
    press("Forget");
    press("Forget");
    press("Join");
    step(3000);
    press(second);
    step(1200);
    assert(join->state == PAIR_COMPARE && label_on(settings_screen, join->code));
    assert(!device_group()->saved.id && test_pair_approve(join->code));
    step(6000);
    assert(device_group()->saved.id == b.group.saved.id);
    assert(label_on(settings_screen, "Member of Table"));
    assert(label_on(settings_screen, "ABCD5678ABCD1234   1 nearby"));
    assert(mtg_theme_current() == theme_named("Island") && test_panel_brightness == 40);
    press("Back");
    assert(label_on(button("Groups"), "Table"));
    groups_message(&a, &b);
    groups_batch(&b.group);
    groups_untouched(&b.group);
    groups_previews(&b.group);
    press("Done");
    groups_remote_font(&b.group);
    groups_gameplay(&b.group);
    groups_wake_after_change(&b.group);
    groups_live_shortcut(&b.group);
    assert(group_value(&a.group, PREF_THEME) == MTG_THEME_DEFAULT);
    assert(group_value(&a.group, PREF_BRIGHTNESS) == DEVICE_BRIGHTNESS_MAX);

    press_side(1150);
    press("Groups");
    // An error returned after the durable write must not resurrect the
    // forgotten membership or its credentials on a subsequent Save.
    test_error_after_commit = ESP_FAIL;
    press("Forget");
    press("Forget");
    test_error_after_commit = ESP_OK;
    assert(!device_group()->saved.id && !device_wifi_saved());
    reboot();
    assert(!group_active(device_group()));
    assert(!device_wifi_saved());
    assert(!device_group_send(TEST_TOPIC, NULL, 0));
    assert(group_save(&b.group, PREF_BRIGHTNESS, 99));
    step(3000);
    assert(device_settings_get().brightness == 64 && test_panel_brightness == 64);
    test_radio_disconnect();
    puts("Legacy migration, recovery, discovery, previews, mid-swipe recolor, grouped Dice and Forget passed");
}
