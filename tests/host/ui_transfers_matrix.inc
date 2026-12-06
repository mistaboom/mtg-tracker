// Drive the board UI with touch. The two other trackers exchange real group
// frames with the UI and each other, including competing claims and grants.
typedef struct {
    tracker_group_t group;
    transfer_t tx;
    tracker_state_t model;
    bool lose_receipt;
} transfer_peer_t;

static transfer_peer_t peer, rival;

static bool peer_transfer_send(void *ctx, const uint8_t *bytes, size_t len)
{
    transfer_peer_t *p = ctx;
    if (p->lose_receipt && p->tx.saved.phase == TRANSFER_CREDITED) return true;
    return test_radio_broadcast(&p->group, bytes, len);
}

static bool peer_accept_store(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    assert(data && len);
    return true;
}

static void peer_transfer_message(void *ctx, uint64_t from, uint16_t topic, const uint8_t *p, size_t n)
{
    transfer_peer_t *receiver = ctx;
    if (topic == QUICK_TOPIC) return; // These peers only implement counter transfers.
    assert(topic == TRANSFER_TOPIC);
    transfer_message(&receiver->tx, from, p, n);
}

static void connect_transfer_peer(transfer_peer_t *p, uint64_t id)
{
    group_io_t io = {.ctx = p, .send = peer_transfer_send, .store = peer_accept_store,
                     .message = peer_transfer_message};
    assert(group_init(&p->group, id, io, NULL, NULL, 0));
    assert(group_create(&p->group, device_group()->saved.id, "Table"));
    assert(transfer_init(&p->tx, &p->group, &p->model, id, peer_accept_store, NULL, NULL, 0));
    test_radio_connect(&p->group);
}

static void advance_transfers(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 20) {
        transfer_tick(&peer.tx, lv_tick_get());
        if (rival.tx.group) transfer_tick(&rival.tx, lv_tick_get());
        step(20);
    }
}

static void assert_transfer_pinned(void)
{
    assert(lv_screen_active() == transfer_screen && !button("Back"));
    finger_down(390, 240);
    finger_move(95, 240);
    assert(lv_obj_get_x(transfer_screen) == 0 && page_slide_target() == transfer_screen);
    finger_up();
    step(200);
    press_side(150);
    press_side(1150);
    assert(lv_screen_active() == transfer_screen && !button("Reset") && !button("Done"));
}

static void transfer_amount_touch(const char *before, bool up, unsigned hold_ms, const char *after)
{
    assert(label_on(transfer_screen, before));
    // Exercise the entire height, independently of the visible number.
    int mid = MTG_SCREEN_SIZE / 2;
    int y = up ? mid - 1 : mid;
    if (hold_ms) y = up ? MTG_TITLE_TOP + MTG_TITLE_HEIGHT / 2 : MTG_SCREEN_SIZE - 1;
    finger_down(mid, y);
    step(hold_ms);
    finger_up();
    assert(label_on(transfer_screen, after));
}

static void transfer_amount_picker(void)
{
    assert(tracker_confirm_name(&tracker.active, "Energy", TRACK_NONCREATURE));
    assert(tracker_adjust(&tracker, 25) && device_tracker_save(true));
    tracker_ui_refresh();
    swipe_to_transfers();
    press_side(150);
    assert(lv_obj_has_state(button("Select all +1/+1"), LV_STATE_DISABLED));
    assert(!lv_obj_has_state(button("Select all counters"), LV_STATE_DISABLED));
    press_side(150);
    assert(lv_screen_active() == transfer_screen && !button("Reset"));
    press_side(1150);
    assert(lv_screen_active() == settings_screen);
    press("Done");
    assert(lv_screen_active() == transfer_screen);
    press("Energy ×25");
    assert(!button("+") && !button("-") && !button("All") && button("Cancel") && button("Accept"));
    press_side(150);
    assert(lv_screen_active() == transfer_screen && button("Accept"));
    transfer_amount_touch("1", false, 0, "0");
    transfer_amount_touch("0", false, 0, "0");
    transfer_amount_touch("0", true, 0, "1");
    transfer_amount_touch("1", true, 650, "11");
    transfer_amount_touch("11", true, 1200, "25"); // Repeated tens clamp at available.
    transfer_amount_touch("25", true, 0, "25");
    transfer_amount_touch("25", false, 650, "15");
    press_side(1150);
    assert(lv_screen_active() == settings_screen);
    press("Done");
    assert(lv_screen_active() == transfer_screen && label_on(transfer_screen, "15"));
    swipe(390, 210, 75, 210);
    assert(lv_screen_active() == transfer_screen && label_on(transfer_screen, "15"));
    screenshot_pixels("transfer-quantity.ppm", framebuffer);
    press("Accept");
    press("Energy   15 of 25");
    transfer_amount_touch("15", false, 0, "14");
    press("Cancel");
    press("Energy   15 of 25");
    transfer_amount_touch("15", true, 650, "25");
    press("Accept");
    press("Energy   25 of 25");
    transfer_amount_touch("25", false, 1750, "0");
    press("Accept");
    assert(button("Energy ×25") && lv_obj_has_state(button("Send"), LV_STATE_DISABLED));
    lv_point_t disabled = center(button("Send"));
    assert_footer_button("Send");
    assert(lv_obj_get_width(button("Send")) > MTG_SCREEN_SIZE * 3 / 4);
    swipe(disabled.x + 120, disabled.y, disabled.x - 120, disabled.y);
    assert(lv_screen_active() == play_screen && tracker.active.quantity == 25);
    reset_tracker();
    swipe_to_transfers();
    assert(!button("Energy ×25"));
    swipe(390, 240, 70, 240);
    assert_fresh();
}

static void swipe_across_pills(void)
{
    swipe_to_transfers();
    lv_point_t point = center(button("Flying ×1"));
    // Outward and cancelled inward drags ending inside the pill cannot toggle it.
    swipe(point.x, point.y, point.x + 145, point.y);
    assert(lv_screen_active() == transfer_screen && button("Flying ×1"));
    finger_down(point.x, point.y);
    finger_move(point.x - 95, point.y);
    step(190);
    finger_up();
    step(200);
    assert(lv_screen_active() == transfer_screen && button("Flying ×1"));
    lv_obj_t *list = lv_obj_get_parent(button("Flying ×1"));
    point = center(button("Stun ×1"));
    unsigned requests = region_requests;
    swipe(point.x, point.y, point.x, point.y - 100);
    step(400);
    assert(lv_screen_active() == transfer_screen && lv_obj_get_scroll_y(list) > 0);
    assert_list_presented(list, requests);
    assert(lv_obj_has_state(button("Send"), LV_STATE_DISABLED));
    point = center(button("Lifelink ×1"));
    sampled_swipe(point, point.x - 210, point.y);
    assert(lv_screen_active() == play_screen && tracker.active.used == 6);
}

static void transfer_pill_swipes(void)
{
    const char *names[] = {"Flying", "Shield", "Stun", "Haste", "First strike", "Lifelink"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); ++i)
        assert(tracker_add_marker(&tracker.active, names[i], MARK_COUNTER));
    assert(device_tracker_save(false));
    tracker_ui_refresh();
    // While the swipe is held, audit both the scrolling summary in the
    // inactive Play preview and the expanded list with stationary labels.
    swipe_across_pills();
    focus(ABILITIES);
    swipe_across_pills();
    reset_tracker();
}

static lv_obj_t *offer_button(const char *name)
{
    lv_obj_t *b = find_button(lv_layer_top(), name);
    assert(b && lv_obj_is_visible(b));
    assert_inside_display(b);
    return b;
}

static void tap_offer(const char *name)
{
    lv_point_t p = center(offer_button(name));
    tap(p.x, p.y);
}

static void assert_offer(const char *sender, const char *selection)
{
    lv_obj_update_layout(lv_layer_top());
    assert_label_shown(lv_layer_top(), sender, true);
    assert_label_shown(lv_layer_top(), selection, true);
    lv_obj_t *hide = offer_button("Dismiss"), *claim = offer_button("Receive");
    assert_footer_edges(hide, claim);
    lv_obj_t *row = lv_obj_get_parent(label_on(lv_layer_top(), selection));
    lv_area_t item, left, right;
    lv_obj_get_coords(row, &item);
    lv_obj_get_coords(hide, &left);
    lv_obj_get_coords(claim, &right);
    assert(item.x1 == left.x1 && item.x2 == right.x2 && item.y2 < left.y1);
}

static void assert_offer_closed(lv_obj_t *screen)
{
    assert(lv_screen_active() == screen && !transfer_locked(device_transfers()));
    assert_label_shown(lv_layer_top(), "Receive", false);
    assert_label_shown(lv_layer_top(), "Dismiss", false);
}

static const counter_list_t shields = {.used = 1, .items = {{"Shield", 2}}};
static const counter_list_t stun = {.used = 1, .items = {{"Stun", 1}}};

static void offer_during_settings(void)
{
    press_side(1150);
    press("Brightness");
    settings_matrix_slider(71);
    step(300);
    assert(test_panel_brightness == 71 && device_settings_get().brightness != 71);
    static uint16_t draft[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    memcpy(draft, framebuffer, sizeof(draft));

    // An existing contact may neither commit the old Save nor claim the new
    // offer, even if it moves directly onto Receive before lifting.
    lv_point_t save = center(button("Save"));
    finger_down(save.x, save.y);
    assert(transfer_send(&peer.tx, &shields) == TX_OK);
    advance_transfers(500);
    lv_point_t receive = center(offer_button("Receive"));
    finger_move(receive.x, receive.y);
    finger_up();
    assert_offer("From 000000123456", "Shield ×2");
    assert(!transfer_locked(device_transfers()));
    // Exercise the same committed output path as a remote Font while the
    // offer covers the brightness draft. Refit without dismissing or claiming.
    uint8_t original_font = mtg_font_current();
    assert(device_settings_save_font((original_font + 1) % MTG_FONT_COUNT));
    advance_transfers(150);
    assert_offer("From 000000123456", "Shield ×2");
    assert_current_family(label_on(lv_layer_top(), "From 000000123456"));
    assert(device_settings_save_font(original_font));
    advance_transfers(150);
    assert_current_family(label_on(offer_button("Receive"), "Receive"));
    tap_offer("Dismiss");
    // Dismiss exposes Cancel in the same slot. Keep this draft on a double tap.
    press("Cancel");
    assert(button("Save"));
    advance_transfers(3000);
    assert_offer_closed(settings_screen);
    assert(test_panel_brightness == 71 && device_settings_get().brightness != 71);
    assert(label_on(settings_screen, "71%") && !memcmp(draft, framebuffer, sizeof(draft)));
    assert(peer.tx.saved.phase == TRANSFER_OFFERING);
    // New offers from another sender cannot evict a still-live dismissal.
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        assert(transfer_send(&rival.tx, &stun) == TX_OK);
        advance_transfers(400);
        assert_offer("From 000000ABCDEF", "Stun ×1");
        tap_offer("Dismiss");
        assert(transfer_cancel(&rival.tx) == TX_OK);
        advance_transfers(200);
        assert_offer_closed(settings_screen);
    }
    step(400); // Start a new tap after the final Dismiss in the Cancel slot.
    press("Cancel");
    press("Done");

    // Dismiss is local. A fresh review on this tracker remains possible.
    swipe_to_transfers();
    traced_tap(center(button("Offer from 000000123456")), 0, 0, 0);
    // Even a new contact cannot claim before the first offer frame is drawn.
    assert_offer("From 000000123456", "Shield ×2");
    traced_tap(receive, 0, 0, 0);
    advance_transfers(200);
    assert_offer("From 000000123456", "Shield ×2");
    assert(transfer_cancel(&peer.tx) == TX_OK);
    advance_transfers(200);
    assert_offer_closed(transfer_screen);
    assert(!button("Offer from 000000123456"));
    swipe_from_transfers();
}

static void offer_during_roll(void)
{
    swipe_to_dice((lv_point_t){340, 240}, "Coin");
    pick_one(1);
    pick_one(1);
    assert_dice("d6");
    supply_throw(6, 5, 0x19417712);
    tap(240, 240);
    assert(next_word == 3);
    counter_list_t mixed = {.used = 2, .items = {{"Shield", 2}, {"Flying", 1}}};
    assert(transfer_send(&peer.tx, &mixed) == TX_OK);
    advance_transfers(400); // Before the 1380 ms throw can finish.
    assert_offer("From 000000123456", "Shield ×2");
    assert_label_shown(lv_layer_top(), "Flying ×1", true);
    screenshot_pixels("transfer-mixed.ppm", framebuffer);
    press_side(1150);
    // The original throw can settle, but handling the covered tracker must
    // not start another one. A second entropy draw would fail esp_random.
    move_board(0, 0, 1, 800);
    shake_board(5);
    move_board(0, 0, 1, 800);
    assert_offer("From 000000123456", "Shield ×2");
    tap_offer("Receive");
    advance_transfers(2000);
    assert_offer_closed(dice_screen);
    assert_dice("d6");
    assert(rendered_d6_number() == 5);
    assert(peer.tx.saved.phase == TRANSFER_SENT && device_transfers()->saved.phase == TRANSFER_RECEIVED);
    assert(counter_available(&tracker.active, "Shield") == 2 && counter_available(&tracker.active, "Flying") == 1);
    swipe(75, 240, 340, 240);
    assert(lv_screen_active() == play_screen);
}

static void offer_queue(void)
{
    assert(transfer_send(&peer.tx, &shields) == TX_OK);
    advance_transfers(500);
    assert_offer("From 000000123456", "Shield ×2");
    lv_point_t receive = center(offer_button("Receive"));
    finger_down(receive.x, receive.y);
    assert(transfer_send(&rival.tx, &stun) == TX_OK);
    advance_transfers(500);
    assert_offer("From 000000123456", "Shield ×2");
    // Replace the first sender's offer in the same model slot. The older
    // waiting Stun must be next, and this lift must claim neither offer.
    assert(transfer_cancel(&peer.tx) == TX_OK);
    assert(transfer_send(&peer.tx, &shields) == TX_OK);
    advance_transfers(500);
    assert_label_shown(lv_layer_top(), "From 000000ABCDEF", false);
    finger_up();
    advance_transfers(200);
    assert(!transfer_locked(device_transfers()));
    assert(peer.tx.saved.phase == TRANSFER_OFFERING && rival.tx.saved.phase == TRANSFER_OFFERING);
    assert_offer("From 000000ABCDEF", "Stun ×1");
    tap_offer("Receive");
    advance_transfers(1500);
    assert(counter_available(&tracker.active, "Stun") == 1);
    assert(rival.tx.saved.phase == TRANSFER_SENT);
    assert_offer("From 000000123456", "Shield ×2");
    assert(transfer_cancel(&peer.tx) == TX_OK);
    advance_transfers(200);
    assert_offer_closed(play_screen);
    assert(counter_available(&tracker.active, "Shield") == 2);
}

static void rival_claim(void)
{
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        transfer_offer_t *o = &rival.tx.offers[i];
        if (!o->ready || o->key.sender != peer.group.device) continue;
        assert(transfer_claim(&rival.tx, &o->key) == TX_OK);
        return;
    }
    assert(false);
}

static void competing_receivers(void)
{
    for (unsigned race = 0; race < 2; ++race) {
        assert(transfer_send(&peer.tx, &shields) == TX_OK);
        advance_transfers(500);
        assert_offer("From 000000123456", "Shield ×2");
        if (race) {
            // Delay this device's first claim. Both recipients have now
            // chosen the same offer before either can learn the decision.
            test_radio_disconnect();
            tap_offer("Receive");
            assert(device_transfers()->saved.phase == TRANSFER_CLAIMING);
            test_radio_connect(&peer.group);
            test_radio_connect(&rival.group);
        }
        rival_claim();
        advance_transfers(2000);
        // The passive observer and the losing claimant both return to Play.
        assert_offer_closed(play_screen);
        if (race) assert(device_transfers()->saved.phase == TRANSFER_DECLINED);
        assert(peer.tx.saved.phase == TRANSFER_SENT && peer.tx.saved.key.recipient == rival.group.device);
        assert(rival.tx.saved.phase == TRANSFER_RECEIVED);
        assert(counter_available(&rival.model.active, "Shield") == 2 * (race + 1));
        assert(counter_available(&tracker.active, "Shield") == 2);
    }
}

static void offer_during_editors(void)
{
    press_edit(STATS);
    tap(140, 140);
    assert(label_on(play_screen, "1/1"));
    counter_list_t pair = {.used = 1, .items = {{"+1/+1", 1}}};
    assert(transfer_send(&peer.tx, &pair) == TX_OK);
    advance_transfers(500);
    assert_offer("From 000000123456", "+1/+1 ×1");
    test_settings_write_error = ESP_FAIL;
    tap_offer("Receive");
    assert_offer("From 000000123456", "+1/+1 ×1");
    assert(!transfer_locked(device_transfers()) && !tracker.active.power_modifier);
    test_settings_write_error = ESP_OK;
    tap_offer("Receive"); // A repeat tap must not accept the replacement prompt.
    assert(!transfer_locked(device_transfers()));
    step(400);
    tap_offer("Receive");
    advance_transfers(1000);
    assert_offer_closed(play_screen);
    assert(label_on(play_screen, "1/1") && tracker.active.base_power == 0);
    press("Save");
    assert_stats(2, 2);

    // A credit changes the inventory while both a single-copy selection
    // and an unfinished number edit exist. Keep the two drafts by name.
    swipe_to_transfers();
    press("+1/+1 ×1");
    press("Shield ×2");
    transfer_amount_touch("1", true, 0, "2");
    assert(transfer_send(&peer.tx, &shields) == TX_OK);
    advance_transfers(500);
    assert_offer("From 000000123456", "Shield ×2");
    tap_offer("Receive");
    advance_transfers(1000);
    assert_offer_closed(transfer_screen);
    transfer_amount_touch("2", true, 0, "3"); // The new inventory raises the original limit.
    transfer_amount_touch("3", false, 0, "2");
    press("Accept");
    assert(button("+1/+1   1 of 1") && button("Shield   2 of 4"));
    swipe_from_transfers();
    reset_tracker();
}

static void offer_interrupts_swipe(void)
{
    const char *names[] = {
        "A long custom counter whose complete name must scroll without hiding its count",
        "Flying", "Shield", "Stun", "Haste", "First strike", "Lifelink"
    };
    tracker_reset(&peer.model);
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); ++i)
        assert(tracker_add_counters(&peer.model.active, names[i], i ? 1 : UINT16_MAX));
    assert(transfer_edit(&peer.tx, true));
    counter_list_t all;
    counter_inventory(&peer.model.active, &all);
    assert(transfer_send(&peer.tx, &all) == TX_OK);
    finger_down(100, 240);
    finger_move(295, 240);
    assert(lv_obj_get_x(play_screen) > 0);
    advance_transfers(1800);
    assert_offer("From 000000123456", names[0]);
    assert_label_shown(lv_layer_top(), "×65535", true);
    assert_inside_display(label_on(lv_layer_top(), "×65535"));
    finger_up();
    assert(lv_screen_active() == play_screen && lv_obj_get_x(play_screen) == 0);
    screenshot_pixels("transfer-long.ppm", framebuffer);
    // Scroll through the complete selection without moving either action.
    lv_point_t receive = center(offer_button("Receive"));
    assert_label_shown(lv_layer_top(), "Lifelink ×1", false);
    lv_obj_t *last = label_on(lv_layer_top(), "Lifelink ×1");
    assert(last);
    for (int i = 0; i < 4 && !lv_obj_is_visible(last); ++i)
        swipe(230, 220, 230, 85);
    assert_label_shown(lv_layer_top(), "Lifelink ×1", true);
    assert(center(offer_button("Receive")).y == receive.y);
    key_level = 0; // KEY3 straddles the withdrawal. Release must not open Reset.
    step(100);
    assert(transfer_cancel(&peer.tx) == TX_OK);
    advance_transfers(300);
    key_level = 1;
    step(100);
    assert_offer_closed(play_screen);
    assert_fresh();
}

static void offer_over_nested_editors(void)
{
    counter_list_t one = {.used = 1, .items = {{"Shield", 1}}};
    assert(tracker_add_counters(&peer.model.active, "Shield", 2));
    assert(transfer_edit(&peer.tx, false));
    press_edit(QUANTITY);
    press("G");
    assert(transfer_send(&peer.tx, &one) == TX_OK);
    advance_transfers(500);
    tap_offer("Receive");
    advance_transfers(1000);
    assert_offer_closed(play_screen);
    assert(!strcmp(picker_heading(), "G") && button("O"));
    press("Cancel");

    // Credit the saved balance and carry the unsaved +1 through both
    // overlays, preserving the foreground brightness draft as well.
    focus(ABILITIES);
    press(PLAY_COUNTER_PREFIX "Shield");
    assert(label_on(play_screen, "1"));
    tap(240, 140);
    assert(label_on(play_screen, "2") && counter_available(&tracker.active, "Shield") == 1);
    press_side(1150);
    press("Brightness");
    settings_matrix_slider(71);
    assert(transfer_send(&peer.tx, &one) == TX_OK);
    advance_transfers(500);
    tap_offer("Receive");
    advance_transfers(1000);
    assert_offer_closed(settings_screen);
    assert(label_on(settings_screen, "71%") && device_settings_get().brightness != 71);
    press("Cancel");
    press("Done");
    assert(label_on(play_screen, "3") && counter_available(&tracker.active, "Shield") == 2);
    press("Save");
    assert(button(PLAY_COUNTER_PREFIX "Shield ×3") && counter_available(&tracker.active, "Shield") == 3);

    // Cancel discards the local decrement while retaining the new credit.
    press(PLAY_COUNTER_PREFIX "Shield ×3");
    tap(240, 290);
    assert(label_on(play_screen, "2") && counter_available(&tracker.active, "Shield") == 3);
    assert(transfer_send(&peer.tx, &one) == TX_OK);
    advance_transfers(500);
    tap_offer("Receive");
    advance_transfers(1000);
    assert_offer_closed(play_screen);
    assert(label_on(play_screen, "3") && counter_available(&tracker.active, "Shield") == 4);
    press("Cancel");
    assert(button(PLAY_COUNTER_PREFIX "Shield ×4") && counter_available(&tracker.active, "Shield") == 4);
    reset_tracker();
}

static void receipt_during_cancel(void)
{
    // The sender can receive both the claim and its final receipt while
    // Cancel is held. The release must report delivery, not a pending grant.
    assert(tracker_add_marker(&tracker.active, "Shield", MARK_COUNTER) && device_tracker_save(false));
    tracker_ui_refresh();
    swipe_to_transfers();
    press("Shield ×1");
    press("Send");
    advance_transfers(2000);
    lv_point_t point = center(button("Cancel"));
    finger_down(point.x, point.y);
    unsigned i = 0;
    while (i < GROUP_PEERS && !peer.tx.offers[i].ready) ++i;
    assert(i < GROUP_PEERS && transfer_claim(&peer.tx, &peer.tx.offers[i].key) == TX_OK);
    advance_transfers(2000);
    assert(device_transfers()->saved.phase == TRANSFER_SENT);
    finger_up();
    assert(label_on(transfer_screen, "Accepted and delivered.") && button("Done"));
    assert(!counter_available(&tracker.active, "Shield"));
    swipe_from_transfers();
    reset_tracker();
}

static void offer_during_transfer_menu(void)
{
    swipe_to_transfers();
    press_side(150);
    lv_obj_t *menu = lv_screen_active();
    assert(lv_obj_has_state(button("Select all counters"), LV_STATE_DISABLED));
    const counter_list_t pair = {.used = 1, .items = {{"+1/+1", 3}}};
    assert(tracker_shift_stats(&peer.model.active, 3, 3));
    assert(transfer_edit(&peer.tx, false));
    assert(transfer_send(&peer.tx, &pair) == TX_OK);
    advance_transfers(500);
    tap_offer("Receive");
    advance_transfers(2000);
    assert_offer_closed(menu);
    assert(!lv_obj_has_state(button("Select all +1/+1"), LV_STATE_DISABLED));
    assert(!lv_obj_has_state(button("Select all counters"), LV_STATE_DISABLED));
    press("Select all counters");
    assert(lv_screen_active() == transfer_screen && button("+1/+1   3 of 3"));
    assert(device_transfers()->saved.phase == TRANSFER_RECEIVED);
    swipe_from_transfers();
    reset_tracker();
}

static void incoming_transfers(void)
{
    connect_transfer_peer(&rival, 0xabcdef);
    assert(tracker_add_counters(&peer.model.active, "Shield", 8));
    assert(tracker_add_marker(&peer.model.active, "Flying", MARK_COUNTER));
    assert(transfer_edit(&peer.tx, false));
    assert(tracker_add_marker(&rival.model.active, "Stun", MARK_COUNTER));
    assert(transfer_edit(&rival.tx, false));
    groups_partial_display();
    advance_transfers(3000);
    offer_during_settings();
    offer_during_roll();
    offer_queue();
    competing_receivers();
    offer_during_editors();
    offer_interrupts_swipe();
    offer_over_nested_editors();
    receipt_during_cancel();
    offer_during_transfer_menu();
}

static void transfer_quick_selection(void)
{
    assert(tracker_shift_stats(&tracker.active, 9, 7));
    assert(tracker_add_marker(&tracker.active, "Trample", MARK_ABILITY));
    assert(tracker_add_counters(&tracker.active, "Shield", 4));
    assert(device_tracker_save(false));
    tracker_ui_refresh();
    tracker_record_t before = tracker.active;
    swipe_to_transfers();
    press_side(150);
    assert(lv_obj_has_state(button("Clear selection"), LV_STATE_DISABLED));
    assert_inside_display(label_on(quick_screen, "Quick Transfer"));
    assert_inside_display(button("Select all +1/+1"));
    assert_inside_display(button("Select all counters"));
    screenshot_pixels("quick-transfer.ppm", framebuffer);
    press("Select all counters");
    assert(lv_screen_active() == transfer_screen && button("Send"));
    assert(button("+1/+1   7 of 7") && button("Shield   4 of 4"));
    assert(label_on(transfer_screen, "11 counters selected"));
    press_side(150);
    press("Back");
    assert(button("Shield   4 of 4"));
    press_side(150);
    press("Select all +1/+1");
    assert(button("+1/+1   7 of 7") && button("Shield ×4"));
    press_side(150);
    press("Clear selection");
    assert(button("+1/+1 ×7") && button("Shield ×4"));
    assert(lv_obj_has_state(button("Send"), LV_STATE_DISABLED));
    assert(!transfer_locked(device_transfers()) && !memcmp(&before, &tracker.active, sizeof(before)));
    swipe_from_transfers();
    reset_tracker();
}

static void test_transfers_matrix(void)
{
    assert(device_group_create());
    connect_transfer_peer(&peer, 0x123456);
    advance_transfers(3000);
    transfer_quick_selection();
    transfer_amount_picker();
    transfer_pill_swipes();

    // Simulate printed Flying plus an explicit copy. The quantity shown on a
    // stack is per creature. Sending explains how to proceed without a debit.
    assert(tracker_add_marker(&tracker.active, "Flying", MARK_ABILITY));
    assert(tracker_add_marker(&tracker.active, "Flying", MARK_COUNTER));
    assert(tracker_add_marker(&tracker.active, "Shield", MARK_COUNTER));
    assert(tracker_add_numbered_ability(&tracker.active, "Ward", 2));
    assert(tracker_shift_stats(&tracker.active, 3, 1));
    assert(tracker_adjust(&tracker, 2) && device_tracker_save(false));
    tracker_ui_refresh();
    swipe_to_transfers();
    assert(!button("Ward ×1") && !button("Ward ×2"));
    assert_inside_display(button("Flying ×1"));
    assert(lv_obj_has_state(button("Send"), LV_STATE_DISABLED));
    press("Flying ×1");
    press("+1/+1 ×1");
    assert(button("Flying   1 of 1") && button("+1/+1   1 of 1"));
    press("Send");
    lv_obj_t *warning = label_on(transfer_screen, "Separate one creature from\nthe stack to move counters.");
    assert(warning && lv_obj_get_style_text_font(warning, 0) == MTG_FONT_BODY);
    assert(!transfer_locked(device_transfers()) && !peer.model.active.used);
    screenshot_pixels("transfer-selection.ppm", framebuffer);
    swipe_from_transfers();
    tap_panel(QUANTITY, 40, 75);
    tap_panel(QUANTITY, 40, 75);
    assert(!tracker.active.quantity);

    // Restore a live reservation. Neither side-key gesture can reset or
    // repurpose the object underneath it. Cancel releases the original items.
    swipe_to_transfers();
    press("Shield ×1");
    press("Shield   1 of 1");
    assert(lv_obj_has_state(button("Send"), LV_STATE_DISABLED));
    press("Shield ×1");
    press("Send");
    assert(button("Cancel") && label_on(transfer_screen, "Shield ×1"));
    assert(device_transfers()->saved.phase == TRANSFER_OFFERING);
    reboot();
    assert(lv_screen_active() == transfer_screen && button("Cancel"));
    assert_transfer_pinned();
    test_settings_write_error = ESP_FAIL;
    press("Cancel");
    assert(device_transfers()->saved.phase == TRANSFER_OFFERING && button("Cancel"));
    assert(!label_on(transfer_screen, "Cancelled.\nNo counters moved."));
    // If a failed write cannot be checked, the UI must not claim success
    // or allow a conflicting decision. On restart this fake store still has
    // the reservation, and Cancel can safely be retried.
    test_settings_read_error = test_settings_write_error = ESP_FAIL;
    press("Cancel");
    assert(label_on(transfer_screen, "Outcome unknown") && !button("Cancel") && !button("Back"));
    test_settings_read_error = test_settings_write_error = ESP_OK;
    reboot();
    assert(lv_screen_active() == transfer_screen && button("Cancel"));
    // A second sender cannot cover our pending Cancel. Its live offer will
    // appear automatically after our own transaction unlocks.
    assert(tracker_add_marker(&peer.model.active, "Stun", MARK_COUNTER));
    assert(transfer_edit(&peer.tx, false));
    assert(transfer_send(&peer.tx, &stun) == TX_OK);
    advance_transfers(1500);
    assert(button("Cancel") && !find_button(lv_layer_top(), "Receive"));

    // Here the flash write succeeds but its return status is lost. Readback
    // must recognize the installed decision before another claim can win.
    test_error_after_commit = ESP_FAIL;
    press("Cancel");
    test_error_after_commit = ESP_OK;
    assert(device_transfers()->saved.phase == TRANSFER_CANCELLED);
    assert(label_on(transfer_screen, "Cancelled.\nNo counters moved.") && !button("Cancel"));
    assert(counter_available(&tracker.active, "Shield") == 1);
    advance_transfers(1500);
    assert_offer("From 000000123456", "Stun ×1");
    assert(transfer_cancel(&peer.tx) == TX_OK);
    advance_transfers(200);
    assert_offer_closed(transfer_screen);
    assert_footer_button("Done");
    press("Done");

    assert(button("Send") && !button("Back"));
    press("Flying ×1");
    press("+1/+1 ×1");
    press("Send");
    assert(button("Cancel") && label_on(transfer_screen, "Flying ×1") &&
           label_on(transfer_screen, "+1/+1 ×1"));
    assert_footer_button("Cancel");
    lv_obj_t *hint = label_on(transfer_screen, "Tap Receive on the tracker\nthat should get the counters.");
    assert(hint && lv_obj_get_style_text_font(hint, 0) == MTG_FONT_BODY);
    advance_transfers(4000);
    assert(peer.tx.offers[0].ready);
    peer.lose_receipt = true;
    // Hold the withdrawal action while a receiver claims the offer. Release
    // cannot undo acceptance or leave a live Cancel action on this page.
    lv_point_t cancel_point = center(button("Cancel"));
    finger_down(cancel_point.x, cancel_point.y);
    assert(transfer_claim(&peer.tx, &peer.tx.offers[0].key) == TX_OK);
    advance_transfers(2000);
    assert(peer.tx.saved.phase == TRANSFER_CREDITED);
    assert(device_transfers()->saved.phase == TRANSFER_ACCEPTED);
    finger_up();
    assert(label_on(transfer_screen, "Already accepted. Waiting for\ndelivery confirmation."));
    assert(!button("Cancel"));
    assert_transfer_pinned();
    screenshot_pixels("transfer-accepted.ppm", framebuffer);
    reboot();
    assert(lv_screen_active() == transfer_screen && !button("Cancel"));
    assert(label_on(transfer_screen, "Accepted. Waiting for\ndelivery confirmation."));
    // A held contact in the empty footer must not dismiss the new Done action.
    finger_down(cancel_point.x, cancel_point.y);
    peer.lose_receipt = false;
    advance_transfers(4000);
    assert(device_transfers()->saved.phase == TRANSFER_SENT);
    finger_up();
    assert(label_on(transfer_screen, "Accepted and delivered.") && button("Done") && !button("Cancel"));
    assert(tracker_find_marker(&tracker.active, "Flying", MARK_COUNTER) < 0);
    assert(tracker_find_marker(&tracker.active, "Flying", MARK_ABILITY) >= 0);
    assert(tracker.active.power_modifier == 2 && !tracker.active.toughness_modifier);
    assert(counter_available(&peer.model.active, "Flying") == 1);
    assert(counter_available(&peer.model.active, "+1/+1") == 1);
    // The adjacent Play preview must already reflect the committed debit.
    finger_down(390, 240);
    finger_move(95, 240);
    assert(lv_obj_get_x(play_screen) > 0 && label_on(play_screen, "2/0"));
    finger_up();
    step(200);
    assert(lv_screen_active() == play_screen);

    // Review and claim from an unnamed tracker. With the link down a tap
    // cannot credit anything. Reboot and reconnect to finish the same claim.
    counter_list_t returning = {.used = 1, .items = {{"Flying", 1}}};
    assert(transfer_send(&peer.tx, &returning) == TX_OK);
    advance_transfers(4000);
    assert_offer("From 000000123456", "Flying ×1");
    screenshot_pixels("transfer-receive.ppm", framebuffer);
    // Expiry closes this overlay. A newly confirmed copy needs a new tap.
    test_radio_disconnect();
    step(11000);
    assert_offer_closed(play_screen);
    test_radio_connect(&peer.group);
    advance_transfers(4000);
    assert_offer("From 000000123456", "Flying ×1");
    test_radio_disconnect();
    tap_offer("Receive");
    assert(device_transfers()->saved.phase == TRANSFER_CLAIMING);
    assert(!counter_available(&tracker.active, "Flying"));
    reboot();
    assert_transfer_pinned();
    test_radio_connect(&peer.group);
    advance_transfers(4000);
    assert(device_transfers()->saved.phase == TRANSFER_RECEIVED);
    assert(!counter_available(&peer.model.active, "Flying"));
    assert(counter_available(&tracker.active, "Flying") == 1);
    swipe_from_transfers();

    // Subsequent edits, a failed edit, and reset must agree with cold boot.
    tap_panel(QUANTITY, 40, 35);
    assert(tracker.active.quantity == 1);
    test_settings_write_error = ESP_FAIL;
    tap_panel(QUANTITY, 40, 35);
    assert(tracker.active.quantity == 1 && button("Close"));
    assert_footer_button("Close");
    test_settings_write_error = ESP_OK;
    press("Close");
    // This game is durable after a transfer. Its hidden Name should return
    // with the restored object, and showing it must preserve the balance.
    press_edit(QUANTITY);
    press("None");
    reboot();
    assert(lv_obj_get_child_count(play_screen) == 2);
    press_side(180);
    press("Show Name");
    assert(tracker.active.quantity == 1 && counter_available(&tracker.active, "Flying") == 1);
    swipe_to_transfers();
    press("Last transfer");
    assert(label_on(transfer_screen, "Counters received."));
    assert_footer_button("Back");
    press("Back");
    assert(button("Send"));
    swipe_from_transfers();
    reset_tracker();
    reboot();
    assert_fresh();
    incoming_transfers();
    test_radio_disconnect();
    puts("Transfer swipes, drafts, Cancel, restart, competing claims, queued overlays and restoration passed");
}
