// Native LVGL, including real pointer samples and the service timer. Supply
// worker snapshots explicitly so a result can change between press and lift.
static void manual_frame(const char *name)
{
    step(100);
    lv_refr_now(display);
    screenshot_pixels(name, framebuffer);
}

static bool visible_copy(lv_obj_t *root, const char *part)
{
    if (lv_obj_check_type(root, &lv_label_class) && lv_obj_is_visible(root)) {
        const char *text = lv_label_get_text(root);
        char flat[256];
        snprintf(flat, sizeof flat, "%s", text);
        for (char *p = flat; *p; ++p) if (*p == '\n') *p = ' ';
        if (strstr(flat, part)) return true;
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(root); ++i)
        if (visible_copy(lv_obj_get_child(root, i), part)) return true;
    return false;
}

static void manual_copy(const char *part)
{
    if (!visible_copy(settings_screen, part)) {
        fprintf(stderr, "Missing visible Update copy '%s'\n", part);
        assert(false);
    }
}

static void installed(const char *text)
{
    lv_obj_t *row = button("Update");
    assert(row);
    lv_obj_t *name = label_on(row, "Update"), *value = label_on(row, text);
    assert(value && lv_obj_is_visible(value) && center(value).y > center(name).y);
    assert(lv_obj_get_style_text_font(value, 0)->line_height < lv_obj_get_style_text_font(name, 0)->line_height);
}

static void manual_offer(update_source_t source)
{
    update_snapshot_t *v = &update.view;
    assert(v->state == UPDATE_CHECKING);
    v->state = UPDATE_OFFER;
    v->busy = false;
    v->source = source;
    v->internet = source == UPDATE_INTERNET ? SOURCE_NEWER : SOURCE_OFFLINE;
    v->nearby = source == UPDATE_NEARBY ? SOURCE_NEWER : SOURCE_NO_PEERS;
    v->internet_version = source == UPDATE_INTERNET ? 43 : 0;
    v->nearby_version = source == UPDATE_NEARBY ? 43 : 0;
    v->candidate.version = 43;
    v->candidate.digest[31] = 0x93;
    step(120);
    manual_copy("Version 43 available");
    assert_footer_edges(button("Not now"), button("Download"));
}

static void manual_unavailable(void)
{
    update_snapshot_t *v = &update.view;
    v->state = UPDATE_DISABLED;
    v->verified = false;
    v->missing_seal = true;
    v->development = true;
    strcpy(v->running, "1");
    press_side(1150);
    manual_frame("manual-settings-top.ppm");
    swipe(240, 320, 240, 170);
    step(500);
    installed("DEV");
    manual_frame("manual-settings-bottom.ppm");
    press("Update");
    assert_label_shown(settings_screen, "DEV", true);
    manual_copy("signed");
    manual_copy("USB");
    assert(!button("Download") && !button("Check again"));
    manual_frame("manual-unsigned.ppm");
    press("Back");
    v->development = false;
    v->running[0] = '\0';
    step(120);
    installed("Version unavailable");
    press("Update");
    manual_copy("Running version unavailable");
    press("Back");
    strcpy(v->running, "42");
    v->missing_seal = false;
    v->verified = true;
    v->state = UPDATE_IDLE;
    v->radio = false;
    step(120);
    installed("Version 42");
    press("Update");
    manual_copy("Wireless is off.");
    assert(!button("Download") && !button("Check again"));
    manual_frame("manual-wireless-off.ppm");
    v->radio = true;
    step(500);
    assert(!update.checks); // Restoring the radio never initiates discovery.
    press("Back");
    v->failed_trial = 43;
    step(120);
    installed("Version 42");
    press("Update");
    manual_copy("Version 43 did not");
    manual_copy("Running version 42");
    manual_frame("manual-rollback.ppm");
    assert(!update.checks && !button("Download"));
    press("Back");
    v->failed_trial = 0;
    step(120);
}

static void manual_results(void)
{
    update_snapshot_t *v = &update.view;
    int y = center(button("Update")).y;
    press("Update");
    assert(update.checks == 1);
    press("Back"); // Leave while the worker has not yet returned either result.
    assert(update.leaves == 1 && center(button("Update")).y == y);
    press("Update");
    assert(update.checks == 2);
    v->internet = v->nearby = SOURCE_CHECKING;
    manual_frame("manual-checking.ppm");
    static const struct {
        update_result_t internet, nearby;
        const char *headline, *frame;
    } cases[] = {
        {SOURCE_CURRENT, SOURCE_CURRENT, "Up to date", "manual-current.ppm"},
        {SOURCE_CURRENT, SOURCE_NO_PEERS, "Current on GitHub", "manual-partial.ppm"},
        {SOURCE_NETWORK, SOURCE_CURRENT, "Current nearby", "manual-nearby-current.ppm"},
        {SOURCE_OFFLINE, SOURCE_NO_GROUP, "No source available", "manual-offline.ppm"},
        {SOURCE_CLOCK, SOURCE_REJECTED, "Could not check", "manual-error.ppm"},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; ++i) {
        assert(v->state == UPDATE_CHECKING);
        v->state = UPDATE_RESULT;
        v->busy = false;
        v->internet = cases[i].internet;
        v->nearby = cases[i].nearby;
        manual_frame(cases[i].frame);
        manual_copy(cases[i].headline);
        assert(!button("Download"));
        assert_footer_edges(button("Back"), button("Check again"));
        unsigned before = update.checks;
        lv_point_t p = center(button("Check again"));
        tap(p.x, p.y);
        tap(p.x, p.y);
        step(400);
        assert(update.checks == before + 1);
    }
    v->state = UPDATE_FAILED;
    v->busy = false;
    v->internet = v->nearby = SOURCE_CONFLICT;
    v->internet_version = v->nearby_version = 43;
    manual_frame("manual-conflict.ppm");
    assert(!button("Download"));
    step(400);
    press("Check again");
}

static void manual_consent(void)
{
    update_snapshot_t *v = &update.view;
    manual_offer(UPDATE_INTERNET);
    // The second tap of Check again lands in the Download slot if
    // discovery finishes quickly. It must not grant consent.
    press("Download");
    assert(!update.requests && button("Download"));
    manual_frame("manual-github.ppm");
    unsigned checks = update.checks;
    swipe(85, 225, 355, 225);
    installed("Version 42");
    assert(update.leaves == 2 && update.checks == checks);
    press("Update");
    manual_offer(UPDATE_INTERNET);
    press("Not now");
    assert(update.leaves == 3 && !update.requests);
    manual_copy("No download started");
    manual_frame("manual-declined.ppm");
    step(400);
    press("Check again");

    // A changed image with the same title must never inherit the press.
    manual_offer(UPDATE_INTERNET);
    step(400);
    lv_point_t p = center(button("Download"));
    finger_down(p.x, p.y);
    v->candidate.digest[31] ^= 1;
    step(100);
    finger_up();
    assert(!update.downloads && !button("Download") && button("Check again"));
    step(400);
    press("Check again");
    manual_offer(UPDATE_INTERNET);
    step(400);
    finger_down(p.x, p.y);
    v->state = UPDATE_EXPIRED;
    v->candidate = (update_identity_t){0};
    step(100);
    finger_up();
    manual_frame("manual-expired.ppm");
    assert(!button("Download") && !update.downloads);
    step(400);
    press("Check again");
    manual_offer(UPDATE_NEARBY);
    manual_frame("manual-nearby.ppm");
    checks = update.checks;

    // A real incoming transfer interrupts a held Download. Removing the
    // overlay restores the same offer without checking or approving it.
    p = center(button("Download"));
    finger_down(p.x, p.y);
    assert(transfer_send(&peer.tx, &shields) == TX_OK);
    advance_transfers(600);
    finger_up();
    assert_offer("From 000000123456", "Shield ×2");
    tap_offer("Dismiss");
    assert(transfer_cancel(&peer.tx) == TX_OK);
    advance_transfers(1000);
    assert(button("Download") && update.checks == checks && !update.downloads);

    unsigned requests = update.requests;
    p = center(button("Download"));
    tap(p.x, p.y);
    tap(p.x, p.y); // Must neither approve twice nor press the new Back to play.
    assert(lv_screen_active() == settings_screen);
    assert(update.downloads == 1 && update.requests == requests + 1);
    manual_copy("You can keep playing while the update downloads");
    assert_footer_edges(button("Back"), button("Back to play"));
    assert(lv_color_eq(lv_obj_get_style_bg_color(button("Back"), 0),
                       lv_obj_get_style_bg_color(button("Back to play"), 0)));
    v->progress = 37;
    manual_frame("manual-downloading.ppm");
    manual_copy("37%");
    press("Back");
    installed("Version 42");
    manual_copy("Firmware update 37%");
    manual_frame("manual-progress.ppm");
    press("Update");
    assert(update.checks == checks && v->state == UPDATE_DOWNLOADING);
    press("Back to play");
    assert(lv_screen_active() == play_screen);
    tap_panel(QUANTITY, 40, 35);
    assert(tracker.active.quantity == 1 && v->state == UPDATE_DOWNLOADING);
    assert(update.downloads == 1 && update.requests == requests + 1);
}

static void manual_background(void)
{
    update_snapshot_t *v = &update.view;
    unsigned checks = update.checks;
    v->state = UPDATE_FAILED;
    v->nearby = SOURCE_INTERRUPTED;
    v->progress = -1;
    v->busy = v->draining = true;
    swipe_to_dice((lv_point_t){340, 240}, "Coin");
    press_side(1150);
    installed("Version 42");
    press("Update");
    assert(!button("Download"));
    press("Check again"); // Even tapping the retry slot cannot start while draining.
    assert(update.checks == checks);
    v->busy = v->draining = false;
    manual_frame("manual-failed.ppm");
    manual_copy("Download interrupted");
    v->verification_failed = true;
    manual_frame("manual-rejected.ppm");
    manual_copy("Could not verify or save");
    assert(!update_ui_active() && !button("Download"));
    step(400);
    press("Check again");
    assert(update.checks == checks + 1 && update.downloads == 1);
    manual_offer(UPDATE_INTERNET);

    // Refit the offer in a contrasting palette without creating new consent.
    assert(device_settings_save_theme(MTG_THEME_BLACKOUT_LOTUS));
    assert(device_settings_save_font(MTG_FONT_MONOSPACE));
    step(300);
    assert(mtg_font_current() == MTG_FONT_MONOSPACE && update.checks == checks + 1);
    assert_footer_edges(button("Not now"), button("Download"));
    manual_frame("manual-blackout.ppm");
    press("Download");
    assert(update.downloads == 2);
    v->progress = 99;
    v->verifying = true;
    manual_frame("manual-verifying.ppm");
    manual_copy("Verifying");
    press("Back");
    installed("Version 42");
    manual_copy("Verifying");
    press("Update");
    assert(update.checks == checks + 1);
    // Entered Settings from Dice. The explicit play action skips Dice.
    press("Back to play");
    assert(lv_screen_active() == play_screen && tracker.active.quantity == 1);
    swipe_to_dice((lv_point_t){340, 240}, "Coin");
    stage_update(43);
    step(200);
    assert(update_ui_active() && lv_screen_active() == dice_screen);
    manual_frame("manual-ready.ppm");
    tap_offer("Next power-on");
    step(200);
    assert_dice("Coin");
    assert(!update_ui_active() && update.choices == 1 && !update.restart);
}

static void manual_deferred(void)
{
    unsigned checks = update.checks;
    update.view.radio = false;
    press_side(1150);
    installed("Version 42");
    manual_copy("Update on next power-on");
    press("Update");
    assert(!update_ui_active());
    manual_frame("manual-deferred.ppm");
    press("Restart choices");
    tap_offer("Next power-on"); // A repeat in the same slot must keep the choices open.
    assert(update_ui_active());
    step(400);
    tap_offer("Next power-on"); // Already saved. No new choice or automatic prompt.
    step(500);
    assert(!update_ui_active() && update.choices == 1);
    press("Restart choices");
    update.fail = true;
    tap_offer("Restart now");
    manual_frame("manual-restart-error.ppm");
    assert(visible_copy(lv_layer_top(), "Could not restart"));
    assert(visible_copy(lv_layer_top(), "your unsaved game"));
    update.fail = false;
    step(400);
    tap_offer("Restart now");
    step(120);
    assert(update.choices == 2 && update.restart && update.block);
    assert(update.checks == checks);
}

static void test_manual_matrix(void)
{
    stage_update(43);
    step(120);
    assert(update_ui_active() && lv_screen_active() == play_screen);
    tap_offer("Next power-on");
    step(500);
    assert(!update_ui_active() && lv_screen_active() == play_screen);
    reboot(); // Fresh worker fixture. Deferred persistence is covered in the installer tests.

    assert(device_group_create());
    connect_transfer_peer(&peer, 0x123456);
    assert(tracker_add_counters(&peer.model.active, "Shield", 8));
    assert(transfer_edit(&peer.tx, false));
    advance_transfers(3000);
    manual_unavailable();
    manual_results();
    manual_consent();
    manual_background();
    manual_deferred();
    test_radio_disconnect();
    puts("Manual checks, exact approval, background play, retry and offline restart choices passed");
}
