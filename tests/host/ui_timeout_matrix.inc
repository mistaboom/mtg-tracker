// Drive the real LVGL timer, side-key debounce, pointer dispatch, overlays,
// shared settings service and dice timer. Skip time only while idle.
static bool black_frame(void)
{
    lv_refr_now(display);
    for (size_t i = 0; i < sizeof(framebuffer) / sizeof(framebuffer[0]); ++i)
        if (framebuffer[i]) return false;
    return true;
}

static void idle_for(unsigned ms)
{
    assert(ms >= 100 && !touching && key_level);
    lv_tick_inc(ms - 100);
    step(100);
}

static void check_idle_play(void)
{
    assert(!device_settings_get().timeout_minutes);
    idle_for(660000);
    assert(!black_frame());
    const unsigned delays[] = {2, 5, 10};
    for (unsigned i = 0; i < 3; ++i) {
        assert(device_settings_save(PREF_TIMEOUT, delays[i]));
        step(100);
        idle_for(delays[i] * 60000u - 500);
        assert(!black_frame());
        idle_for(600);
        assert(black_frame());
        if (i == 2) {
            key_level = 0;
            step(TRACKER_SERVICE_PERIOD_MS);
            key_level = 1;
            step(TRACKER_SERVICE_PERIOD_MS); // A bounce, not a completed wake press.
        }
        press_side(i ? 1150 : 140);
        assert(lv_screen_active() == play_screen && !black_frame());
    }

    assert(device_settings_save(PREF_TIMEOUT, 2));
    assert(device_settings_save_theme(MTG_THEME_BLACKOUT_LOTUS));
    reboot();
    assert(device_settings_get().timeout_minutes == 2);
    simulated_battery = (battery_icon_t){BATTERY_CHARGING, 5};
    step(100);
    unsigned saves = test_settings_commits;
    int32_t before = tracker.active.quantity;
    lv_point_t point = panel_point(QUANTITY, 65, 25);
    idle_for(120200);
    assert(black_frame()); // Includes the battery overlay.
    screenshot_pixels("power-timeout.ppm", framebuffer);
    power_key_level = true;
    step(1400);
    assert(!black_frame() && label_on(lv_layer_sys(), "Hold to power off"));
    power_key_level = false;
    step(100);
    assert(!shutdown_requests && !label_on(lv_layer_sys(), "Hold to power off"));
    idle_for(120200);
    assert(black_frame());
    finger_down(point.x, point.y);
    assert(!black_frame());
    step(1300);
    finger_move(8, point.y);
    finger_up();
    step(200);
    assert(lv_screen_active() == play_screen && tracker.active.quantity == before);
    assert(test_settings_commits == saves && !update.checks);
    assert(framebuffer[15 * MTG_SCREEN_SIZE + 49] == lv_color_to_u16(mtg_palette().battery_mint));
    idle_for(120200);
    assert(black_frame());
    tap(point.x, point.y);
    assert(!black_frame() && tracker.active.quantity == before);
    tap(point.x, point.y);
    assert(tracker.active.quantity == before + 1);

    // A fresh contact just before the deadline keeps play awake throughout.
    idle_for(119500);
    finger_down(point.x, point.y);
    step(550);
    assert(!black_frame());
    finger_up();
    press_edit(QUANTITY);
    idle_for(120200);
    assert(!black_frame() && button("Cancel")); // Editor uses the same screen.
    press("Cancel");
    press_side(1150);
    idle_for(120200);
    assert(!black_frame() && lv_screen_active() == settings_screen);
    press("Done");

    // Warnings wake once per transition. Charging changes stay unobtrusive.
    idle_for(120200);
    assert(black_frame());
    simulated_battery = (battery_icon_t){BATTERY_FULL, 5};
    step(100);
    assert(black_frame());
    simulated_battery = (battery_icon_t){BATTERY_LOW, 1};
    step(100);
    assert(!black_frame());
    idle_for(120200);
    assert(black_frame());
    simulated_battery = (battery_icon_t){BATTERY_CRITICAL, 0};
    step(100);
    assert(!black_frame());
    assert(framebuffer[15 * MTG_SCREEN_SIZE + 49] == lv_color_to_u16(mtg_palette().battery_red));
    simulated_battery = (battery_icon_t){0};
    idle_for(120200);
    assert(black_frame());
    stage_update(43);
    step(150);
    assert(!black_frame() && update_ui_active() && !update.choices);
    idle_for(120200);
    assert(!black_frame() && update_ui_active());
    tap_offer("Next power-on");
}

static void check_motion_switch(void)
{
    assert(device_settings_save(PREF_MOTION, 0));
    reboot();
    swipe_to_dice((lv_point_t){390, 236}, "Coin");
    assert(!imu.active && !imu.starts && host_entropy_active);
    unsigned polls = imu.polls;
    shake_board(5);
    assert(imu.polls == polls);
    pick_one(1);
    assert(picker_index() == DICE_D4);
    tap_roll(4, 3);
    step(150);
    assert(device_settings_save(PREF_MOTION, 1));
    step(120);
    assert(imu.active && imu.polls > polls);
    assert(device_settings_save(PREF_MOTION, 0));
    step(120);
    assert(!imu.active);
    matrix_await_landing();
    matrix_canvas = lv_canvas_create(lv_layer_sys());
    lv_obj_set_hidden(matrix_canvas, true);
    matrix_check_face(&dice_catalog[DICE_D4], 3);
    lv_obj_delete(matrix_canvas);

    rng_stuck = true;
    tap(240, 240);
    assert(button("Retry"));
    rng_stuck = false;
    supply_throw(4, 1, 123);
    press("Retry");
    matrix_await_landing();
    assert(next_word == 3 && !imu.active);
    idle_for(120200);
    assert(!black_frame() && lv_screen_active() == dice_screen);
    swipe(85, 230, 344, 230);
    assert(lv_screen_active() == play_screen);
}

static void check_incoming_wake(void)
{
    assert(device_group_create());
    group_io_t io = {.ctx = &peer, .send = peer_transfer_send, .store = peer_accept_store,
                     .message = peer_transfer_message};
    assert(group_init(&peer.group, 0x123456, io, NULL, NULL, 0));
    test_radio_connect(&peer.group);
    idle_for(120200);
    assert(black_frame());
    group_discover(&peer.group, true);
    step(3000);
    assert(group_join(&peer.group, device_group()->saved.id));
    test_pair_guest(&peer.group);
    step(1200);
    assert(!black_frame() && device_pair_status()->state == PAIR_REQUEST);
    assert(device_pair_decide(device_pair_status()->generation, test_pair_code()));
    step(5000);
    assert(peer.group.saved.id == device_group()->saved.id);
    assert(transfer_init(&peer.tx, &peer.group, &peer.model, 1, peer_accept_store, NULL, NULL, 0));
    assert(tracker_add_counters(&peer.model.active, "Shield", 8));
    assert(transfer_edit(&peer.tx, false));
    advance_transfers(3000);
    swipe_to_dice((lv_point_t){390, 236}, dice_catalog[DICE_D4].label);
    assert(!imu.active);
    assert(group_save(&peer.group, PREF_MOTION, 1));
    advance_transfers(500);
    assert(imu.active && group_revision(device_group(), PREF_MOTION)->writer == peer.group.device);
    move_board(0, 0, 1, 800);
    assert(group_save(&peer.group, PREF_MOTION, 0));
    advance_transfers(500);
    assert(!imu.active);
    unsigned polls = imu.polls;
    shake_board(4);
    assert(imu.polls == polls);
    swipe(85, 230, 344, 230);
    idle_for(120200);
    assert(black_frame());
    assert(group_save(&peer.group, PREF_TIMEOUT, 0));
    advance_transfers(3000);
    assert(!black_frame() && !device_settings_get().timeout_minutes);
    assert(group_save(&peer.group, PREF_TIMEOUT, 2));
    advance_transfers(1000);
    idle_for(120200);
    assert(black_frame());
    advance_transfers(3000);
    assert(transfer_send(&peer.tx, &shields) == TX_OK);
    advance_transfers(600);
    assert(!black_frame() && transfer_ui_overlay_active() && !update.checks);
    tap_offer("Dismiss");
    test_radio_disconnect();
}

static void test_timeout_matrix(void)
{
    check_idle_play();
    check_motion_switch();
    check_incoming_wake();
    puts("Idle play, full wake contacts, alerts, peer decisions, motion switching and tap-only Dice passed");
}
