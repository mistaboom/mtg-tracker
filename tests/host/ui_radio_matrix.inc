// Exercise the board policy around the actual group, transfer and settings
// engines. The native adapter stands in for the physical station and NVS.
static void incoming_shutdown_wake(void)
{
    test_radio_disconnect();
    test_settings_backend_reset();
    reboot();
    ui_peer_t other = {0};
    power_pair(&other);
    tracker_group_t *g = &other.group;
    assert(device_settings_save(PREF_TIMEOUT, 2));
    step(500);
    idle_for(121000);
    assert(black_frame());
    update.view.busy = true;
    assert(group_save(g, PREF_RADIO, 0));
    group_pref_t off = *group_revision(g, PREF_RADIO);
    for (unsigned i = 0; i < 12; ++i) {
        group_shutdown_tick(g, lv_tick_get(), false);
        step(100);
    }
    assert(!black_frame() && device_wireless_enabled());
    assert(device_power_status().incoming && device_power_status().wait == POWER_UPDATE);
    assert(!group_shutdown_status(g).confirmed && group_shutdown_status(g).busy == 1);
    assert(lv_screen_active() == settings_screen && button("Back to play"));
    screenshot_pixels("power-received-busy.ppm", framebuffer);
    update.view.busy = false;
    for (unsigned i = 0; i < 60 && device_wireless_enabled(); ++i) {
        group_shutdown_tick(g, lv_tick_get(), false);
        step(100);
    }
    step(500);
    assert(!device_wireless_enabled() && group_shutdown_status(g).confirmed == 1);
    assert(group_radio_matches(device_group(), &off) && button("Done"));
    screenshot_pixels("power-received-done.ppm", framebuffer);
    press("Done");
    step(500);
    assert(lv_screen_active() == play_screen && !device_power_needs_review());
    reboot();
    assert(!device_wireless_enabled() && lv_screen_active() == play_screen);
    assert(device_settings_save(PREF_RADIO, 1));
    step(3000);
    assert(group_value(g, PREF_RADIO) && device_wireless_enabled() && !update.checks);
    test_radio_disconnect();
}

static void recovered_shutdown_scope(void)
{
    test_settings_backend_reset();
    reboot();
    assert(device_group_create());
    uint64_t id = device_group()->saved.id;
    uint64_t clock = device_group()->saved.clock;
    unsigned writes = test_settings_commits;
    test_settings_read_error = ESP_FAIL;
    reboot();
    assert(!device_group_storage_ok() && !device_group()->saved.id);
    press_side(1150);
    power_menu();
    press("Wireless radio  On");
    press("Motion dice  On");
    press("Save");
    manual_copy("Could not load settings");
    power_choice("Back to Power");
    assert(button("Save") && test_settings_commits == writes);

    // Retrying the same draft must discover the saved group before deciding
    // scope. The recovered group cannot receive Off without consent.
    test_settings_read_error = ESP_OK;
    power_choice("Save");
    assert(button("Share and turn off") && device_group()->saved.id == id);
    assert(test_settings_commits == writes && device_group()->saved.clock == clock);
    power_choice("Cancel");
    assert(button("Wireless radio  Off") && button("Motion dice  Off"));
    power_choice("Save");
    power_choice("This tracker only");
    step(2200);
    reboot();
    assert(device_group()->saved.id == id && device_group()->saved.radio_local_off);
    assert(!device_wireless_enabled() && !device_settings_get().motion);
    assert(!group_revision(device_group(), PREF_RADIO)->counter);
    assert(device_group()->saved.clock == clock + 1);

    // A scan must check the recovered local exception, too.
    test_settings_read_error = ESP_FAIL;
    reboot();
    assert(!device_group_storage_ok() && !device_wifi_scan());
    test_settings_read_error = ESP_OK;
    assert(!device_wifi_scan() && !device_wifi_status()->scanning);
    assert(!device_wireless_enabled() && device_group()->saved.id == id);
}

static void empty_group_shutdown(void)
{
    test_settings_backend_reset();
    reboot();
    assert(device_group_create());
    uint64_t id = device_group()->saved.id;
    press_side(1150);
    power_menu();
    press("Wireless radio  On");
    press("Save");
    power_choice("Share and turn off");
    group_pref_t off = *group_revision(device_group(), PREF_RADIO);
    assert(off.human && !off.value && device_wireless_enabled());
    manual_frame("power-search.ppm");
    assert(!button("Back to Power") && !button("Back"));
    manual_copy("Looking for other trackers");
    assert(group_radio_matches(device_group(), &off));
    assert(button("Keep on") && button("Finish on this tracker"));
    step(4500);
    assert(!device_power_status().known && !device_power_status().confirmed);
    assert(!device_wireless_enabled() && button("Done") && !button("Save"));
    step(15000);
    manual_copy("No other tracker confirmed.");
    assert(!visible_copy(settings_screen, "0 of 0"));
    manual_frame("power-alone-result.ppm");
    power_choice("Done");
    assert(!device_wireless_enabled() && button("Wireless radio  Off") && button("Save"));
    power_row("Wireless radio  Off", 0, true, MTG_THEME_DEFAULT);
    assert(!visible_copy(settings_screen, "confirmed"));
    manual_frame("power-alone.ppm");
    reboot();
    assert(!device_wireless_enabled() && device_group()->saved.id == id);
    assert(group_radio_matches(device_group(), &off) && !device_group()->saved.radio_pending);
    press_side(1150);
    power_menu();
    assert(!visible_copy(settings_screen, "confirmed"));
    press("Wireless radio  Off");
    press("Save");
    step(500);
    assert(device_wireless_enabled() && button("Power") && button("Done") && !update.checks);

    // A protected wait can still be left. Reopen live progress from the
    // row and finish early without creating another edit.
    power_menu();
    press("Wireless radio  On");
    press("Save");
    update.view.busy = true;
    power_choice("Share and turn off");
    off = *group_revision(device_group(), PREF_RADIO);
    manual_copy("Wireless stays on");
    power_choice("Back");
    power_choice("Back");
    update.view.busy = false;
    power_menu();
    manual_copy("Tap for shutdown options");
    press("Wireless radio  On");
    manual_copy("Looking for other trackers");
    power_choice("Finish on this tracker");
    step(300);
    assert(!device_wireless_enabled() && group_radio_matches(device_group(), &off));
    manual_copy("No other tracker confirmed.");
    power_choice("Done");
    assert(button("Wireless radio  Off") && button("Save"));
    assert(!visible_copy(settings_screen, "confirmed"));
    press("Wireless radio  Off");
    press("Save");
    step(300);

    // A failed radio cannot establish that the group is empty.
    power_menu();
    press("Wireless radio  On");
    press("Save");
    test_radio_failed = true;
    power_choice("Share and turn off");
    step(13000);
    assert(device_power_status().phase == POWER_PARTIAL && !device_power_status().known);
    manual_copy("Sharing incomplete");
    manual_copy("Wireless is unavailable");
    assert(button("Retry") && button("Finish on this tracker"));
    manual_frame("power-no-replies.ppm");
    test_radio_failed = false;
    power_choice("Retry");
    power_choice("Keep on");
    power_choice("Save");
    step(5000);
    assert(device_settings_get().radio && device_wireless_enabled() && button("Done"));
}

static void deferred_after_forget(void)
{
    test_settings_backend_reset();
    reboot();
    ui_peer_t other = {0};
    power_pair(&other);
    test_radio_disconnect();
    assert(device_settings_save(PREF_RADIO, 0));
    step(13000);
    assert(device_power_later());
    group_pref_t original = *group_revision(device_group(), PREF_RADIO);
    assert(device_group_forget());
    reboot();
    assert(device_wireless_enabled() && device_power_status().deferred);
    assert(group_radio_matches(device_group(), &original));
    press_side(1150);
    power_menu();
    press("Wireless radio  On");
    manual_copy("Wireless is still on.");
    assert(!button("Retry") && button("Finish on this tracker"));
    screenshot_pixels("power-left-group.ppm", framebuffer);
    power_choice("Keep on");
    power_choice("Save");
    assert(device_wireless_enabled() && device_settings_get().radio);
    assert(group_revision(device_group(), PREF_RADIO)->counter == original.counter + 1);
}

static void test_radio_matrix(void)
{
    wifi_network_t network = {.ssid = "Fixture", .channel = 6, .bssid = {1}, .open = true};
    assert(device_wifi_connect(&network, ""));
    step(150);
    test_wifi_finish(NET_ONLINE);
    assert(device_wifi_online() && device_wifi_scan());
    update.view.state = UPDATE_DOWNLOADING;
    update.view.busy = true;
    assert(device_settings_save(PREF_RADIO, 0));
    group_pref_t off = *group_revision(device_group(), PREF_RADIO);
    step(500);
    assert(device_wireless_enabled() && device_wifi_online());
    assert(device_power_status().wait == POWER_UPDATE);
    update.view.verifying = true;
    update.view.busy = false;
    step(200);
    assert(device_wireless_enabled());
    update.view.verifying = false;
    update.view.state = UPDATE_IDLE;
    step(200);
    assert(!device_wireless_enabled() && device_power_status().phase == POWER_COMPLETE);
    assert(!device_wifi_online() && !device_wifi_scan() && !device_wifi_status()->scanning);
    assert(!device_wifi_connect(&network, "") && !device_wifi_off() && !device_wifi_resume());
    assert(!device_group_create() && !device_group_join(123) && !device_group_forget());
    device_group_discover(true);
    assert(!device_group()->discovering);
    assert(device_wifi_enabled() && device_wifi_saved());
    reboot();
    assert(!device_wireless_enabled() && !device_update_snapshot().radio);
    assert(group_revision(device_group(), PREF_RADIO)->counter == off.counter);
    assert(device_settings_save(PREF_RADIO, 1));
    step(300);
    assert(device_wifi_status()->state == NET_CONNECTING && device_update_snapshot().radio);
    assert(group_revision(device_group(), PREF_RADIO)->counter > off.counter);
    assert(!update.checks && !update.downloads);

    // A radio-only exception can be requested while a reservation is live.
    // A reboot must let it finish without clearing the saved exception.
    assert(device_group_create() && device_wifi_off());
    uint64_t table = device_group()->saved.id;
    assert(tracker_add_marker(&tracker.active, "Stun", MARK_COUNTER));
    assert(device_tracker_save(false));
    assert(transfer_send(device_transfers(), &stun) == TX_OK);
    group_edit_t local = {PREF_RADIO, 0};
    assert(device_settings_save_edits(&local, 1, true));
    step(300);
    assert(device_wireless_enabled() && device_power_status().wait == POWER_TRANSFER);
    reboot();
    assert(device_wireless_enabled() && transfer_locked(device_transfers()));
    assert(device_group()->saved.radio_local_off && group_value(device_group(), PREF_RADIO));
    press("Cancel");
    step(4500);
    assert(!device_wireless_enabled() && !transfer_locked(device_transfers()));
    assert(lv_screen_active() == transfer_screen && !button("Send"));
    assert(label_on(transfer_screen, "Wireless is off.") && button("Open Power") && button("Play"));
    screenshot_pixels("power-transfer-off.ppm", framebuffer);
    press("Play");
    assert(lv_screen_active() == play_screen);
    swipe_to_transfers();
    press("Open Power");
    assert(lv_screen_active() == settings_screen && button("Back") && button("Save"));
    press("Back");
    assert(lv_screen_active() == transfer_screen && button("Open Power"));
    uint64_t clock = device_group()->saved.clock;
    press("Open Power");
    press("Wireless radio  Off");
    press("Save");
    step(300);
    assert(lv_screen_active() == transfer_screen);
    assert(device_wireless_enabled() && button("Send") && !button("Open Power"));
    manual_frame("power-return-transfers.ppm");
    assert(device_group()->saved.id == table && device_group()->saved.clock == clock);
    assert(!device_wifi_enabled() && device_wifi_saved() && device_wifi_status()->state == NET_OFF);
    assert(!update.checks && !update.downloads);
    incoming_shutdown_wake();
    recovered_shutdown_scope();
    empty_group_shutdown();
    deferred_after_forget();
}
