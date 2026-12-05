// Use the same group, transaction wire and real LVGL touch paths as Transfers.
static void check_restart_prompt(void)
{
    lv_obj_t *now = offer_button("Restart now"), *later = offer_button("Next power-on");
    lv_obj_t *warning = label_on(lv_layer_top(),
        "Restarting may clear\nyour unsaved game.\nTo keep playing, choose\nNext power-on.");
    lv_obj_t *version = label_on(lv_layer_top(), "Version 4294967295");
    assert_current_family(label_on(lv_layer_top(), "Firmware ready"));
    assert_current_family(version);
    assert_current_family(warning);
    assert_current_family(label_on(now, "Restart now"));
    assert_current_family(label_on(later, "Next power-on"));
    assert(lv_obj_get_y(version) + lv_obj_get_height(version) < lv_obj_get_y(warning));
    assert(lv_obj_get_y(warning) + lv_obj_get_height(warning) < lv_obj_get_y(now));
    assert_footer_edges(now, later);
}

static void test_updates_matrix(void)
{
    assert(update.inputs && device_group_create());
    connect_transfer_peer(&peer, 0x123456);
    assert(tracker_add_counters(&peer.model.active, "Shield", 8));
    assert(transfer_edit(&peer.tx, false));
    advance_transfers(3000);

    update.view.state = UPDATE_DOWNLOADING;
    update.view.progress = 37;
    tap_panel(QUANTITY, 40, 35);
    assert(tracker.active.quantity == 1);
    press_side(1150);
    assert_label_shown(settings_screen, "Firmware update 37%", true);
    update.view.progress = 91;
    step(80);
    assert_label_shown(settings_screen, "Firmware update 91%", true);
    press("Brightness");
    settings_matrix_slider(71);
    step(300);
    static uint16_t draft[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    memcpy(draft, framebuffer, sizeof(draft));
    lv_point_t save = center(button("Save"));
    finger_down(save.x, save.y);
    stage_update(UINT32_MAX);
    step(120);
    finger_up();
    assert(!update.choices && device_settings_get().brightness != 71);
    check_restart_prompt();
    screenshot_pixels("firmware-ready.ppm", framebuffer);

    // Refit the warning and both actions while preserving the offer and
    // the exact settings draft underneath. Finish in the original family.
    uint8_t original = mtg_font_current();
    for (unsigned i = 1; i <= MTG_FONT_COUNT; ++i) {
        assert(device_settings_save_font((original + i) % MTG_FONT_COUNT));
        step(150);
        check_restart_prompt();
        assert(!update.choices);
    }

    // A new transfer cancels a held restart. On dismissal the unanswered
    // firmware question returns, leaving the exact brightness draft intact.
    lv_point_t restart = center(offer_button("Restart now"));
    finger_down(restart.x, restart.y);
    assert(transfer_send(&peer.tx, &shields) == TX_OK);
    advance_transfers(600);
    finger_up();
    assert(update.busy && !update.choices && !update_ui_active());
    assert_offer("From 000000123456", "Shield ×2");
    tap_offer("Dismiss");
    // Dismiss and Restart now share a slot. A double tap must not restart.
    tap(restart.x, restart.y);
    assert(update_ui_active() && !update.busy && !update.choices);
    update.fail = true;
    tap_offer("Next power-on");
    assert_label_shown(lv_layer_top(), "Could not save. Try again.", true);
    update.fail = false;
    step(400);
    tap_offer("Next power-on");
    // Once the dialog closes, the same position belongs to the untouched
    // brightness draft. Neither a second nor a third tap may commit it.
    assert(!update_ui_active() && button("Save"));
    tap(save.x, save.y);
    tap(save.x, save.y);
    assert(button("Cancel") && device_settings_get().brightness != 71);
    advance_transfers(3000);
    assert(!update_ui_active() && update.choices == 1 && !update.restart);
    assert(!memcmp(draft, framebuffer, sizeof(draft)));
    assert(tracker.active.quantity == 1);
    press("Cancel");
    assert_label_shown(settings_screen, "Update on next power-on", true);
    press("Done");
    assert(transfer_cancel(&peer.tx) == TX_OK);
    advance_transfers(1000);

    // A pending local handoff must leave Cancel reachable. When resolved,
    // test the other choice and the input barrier while restart is queued.
    assert(tracker_add_marker(&tracker.active, "Stun", MARK_COUNTER));
    assert(device_tracker_save(false));
    tracker_ui_refresh();
    swipe_to_transfers();
    press("Stun ×1");
    press("Send");
    stage_update(UINT32_MAX);
    advance_transfers(500);
    assert(update.busy && !update_ui_active() && button("Cancel"));
    press("Cancel");
    step(120);
    assert(!update.busy && update_ui_active());
    tap_offer("Restart now");
    step(120);
    assert(update.choices == 2 && update.restart && update.block);
    assert_label_shown(lv_layer_top(), "Checking firmware...", true);
    lv_point_t done = center(button("Done"));
    tap(done.x, done.y);
    press_side(1150);
    assert(lv_screen_active() == transfer_screen && button("Done"));
    // Even bypassing the modal cannot commit a new handoff after restart
    // has been queued. This also covers a failed overlay allocation.
    assert(transfer_send(device_transfers(), &stun) == TX_STORAGE);
    assert(!transfer_locked(device_transfers()));
    test_radio_disconnect();
    puts("Firmware progress, transfer priority, draft preservation and restart barrier passed");
}
