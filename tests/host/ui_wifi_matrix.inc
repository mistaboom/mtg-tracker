// Native touches exercise the real Settings UI and pairing engine. Association
// and DHCP are injected by the board adapter. Never print drafts or Join codes.
static void tap_private(char c)
{
    char key[] = {c, 0};
    lv_obj_t *b = button(c == ' ' ? "Space" : key);
    assert(b && private_touch);
    lv_point_t p = center(b);
    tap(p.x, p.y);
}

static void check_keys(bool seen[128])
{
    assert_keyboard_grid(lv_obj_get_parent(button("Erase")), false);
    for (int c = ' '; c <= '~'; ++c) {
        char text[] = {(char)c, 0};
        lv_obj_t *b = button(c == ' ' ? "Space" : text);
        if (!b) continue;
        assert_inside_display(b);
        lv_obj_t *label = lv_obj_get_child(b, 0);
        lv_font_glyph_dsc_t glyph;
        assert(lv_font_get_glyph_dsc(lv_obj_get_style_text_font(label, 0), &glyph, c, 0));
        assert(!glyph.is_placeholder);
        seen[c] = true;
    }
}

static void wifi_keyboard(void)
{
    assert(private_touch && button("Connect"));
    assert_inside_display(button("Show"));
    screenshot_pixels("wifi-keyboard.ppm", framebuffer);
    bool seen[128] = {0};
    check_keys(seen);
    press("ABC");
    check_keys(seen);
    press("123");
    check_keys(seen);
    press("More");
    check_keys(seen);
    for (int i = ' '; i <= '~'; ++i) assert(seen[i]);
    press("abc");
    assert(lv_obj_has_state(button("Erase"), LV_STATE_DISABLED));
    tap_private('x');
    assert(!lv_obj_has_state(button("Erase"), LV_STATE_DISABLED));
    press("Erase");
    assert(lv_obj_has_state(button("Erase"), LV_STATE_DISABLED));
    tap_private('x');
    press("Connect");
    assert(label_on(settings_screen, "Enter at least 8 characters"));
    press("Cancel");
    assert(!private_touch && !device_wifi_saved());
}

static void wifi_standalone(void)
{
    press_side(1150);
    assert(!private_touch && label_on(button("Groups"), "Standalone"));
    open_wifi_settings();
    lv_area_t hint, find;
    lv_obj_get_coords(label_on(settings_screen, "Disconnect keeps nearby groups available"), &hint);
    lv_obj_get_coords(button("Find network"), &find);
    assert(hint.y2 < find.y1);
    press("Back");
    press("Done");
    assert_fresh();
    press_side(1150);
    open_wifi_settings();
    press("Find network");
    assert(label_on(settings_screen, "Searching..."));
    settings_matrix_navigation("2.4 GHz networks", "Back");
    assert_footer_button("Scan again");
    assert(lv_obj_has_state(button("Scan again"), LV_STATE_DISABLED));
    wifi_status_t *s = test_wifi_radio();
    test_wifi_finish(NET_OFF);
    step(120);
    assert(label_on(settings_screen, "No networks detected"));
    assert_inside_display(button("Hidden network"));
    assert_settings_row(button("Hidden network"));
    assert(lv_obj_get_height(button("Hidden network")) == MTG_ACTION_HEIGHT);
    screenshot_pixels("wifi-scan-empty.ppm", framebuffer);
    press("Scan again");
    s->unnamed_count = 4;
    test_wifi_finish(NET_OFF);
    step(120);
    assert(label_on(settings_screen, "Only hidden networks found"));
    screenshot_pixels("wifi-scan-hidden.ppm", framebuffer);
    press("Hidden network");
    assert(private_touch && label_on(settings_screen, "Enter the exact name (SSID)"));
    press("Cancel");
    assert(!private_touch && !device_wifi_saved());
    assert(label_on(settings_screen, "Only hidden networks found"));
    press("Scan again");
    s->unsupported_count = 2;
    s->unnamed_count = 4;
    test_wifi_finish(NET_OFF);
    step(120);
    assert_inside_display(label_on(settings_screen, "Unsupported security (2)"));
    assert_inside_display(label_on(settings_screen, "Hidden names (4)"));
    screenshot_pixels("wifi-scan-security.ppm", framebuffer);
    press("Scan again");
    assert(!button("Hidden network") && label_on(settings_screen, "Searching..."));
    s->outside_count = 1;
    test_wifi_finish(NET_OFF);
    step(120);
    assert(label_on(settings_screen, "Unsupported channel (1)"));
    press("Scan again");
    s->scan_error = true;
    test_wifi_finish(NET_OFF);
    step(120);
    assert(label_on(settings_screen, "Scan failed. Try again") && button("Hidden network"));
    press("Scan again");
    s->count = 3;
    s->aps[0] = (wifi_network_t){.ssid = "Table", .bssid = {2,0,0,1,2,3}, .channel = 1};
    s->aps[1] = (wifi_network_t){.ssid = "Table", .bssid = {2,0,0,4,5,6}, .channel = 11};
    s->aps[2] = (wifi_network_t){.ssid = "Lobby", .bssid = {2,0,0,7,8,9}, .channel = 6, .open = true};
    test_wifi_finish(NET_OFF);
    step(120);
    const char *a = "Channel 1   010203   Password", *b = "Channel 11   040506   Password";
    assert(button(a) && button(b) && button(a) != button(b));
    assert_settings_row(button(a));
    screenshot_pixels("wifi-networks.ppm", framebuffer);
    // A changed scan must not redirect a held press to a different AP.
    lv_point_t hit = center(button(a));
    finger_down(hit.x, hit.y);
    wifi_network_t swap = s->aps[0];
    s->aps[0] = s->aps[1];
    s->aps[1] = swap;
    ++s->generation;
    step(120);
    finger_up();
    assert(button(b) && !private_touch);
    // Cancel from a scrolled result should return to that same place.
    for (unsigned i = 3; i < 7; ++i) {
        s->aps[i] = s->aps[2];
        s->aps[i].bssid[5] = i;
        snprintf(s->aps[i].ssid, sizeof(s->aps[i].ssid), "Lobby %u", i);
    }
    s->count = 7;
    ++s->generation;
    step(120);
    lv_obj_scroll_to_view(button("Lobby 6"), LV_ANIM_OFF);
    lv_point_t last = center(button("Lobby 6"));
    press("Lobby 6");
    assert(button("Connect") && !private_touch);
    lv_obj_t *warning = label_on(settings_screen, "No password or\nWi-Fi encryption");
    assert(warning && lv_obj_get_style_text_font(warning, 0) == MTG_FONT_BODY);
    test_settings_write_error = ESP_FAIL;
    press("Connect");
    test_settings_write_error = ESP_OK;
    assert(label_on(settings_screen, "Could not save network") && button("Connect") && !device_wifi_saved());
    press("Cancel");
    assert(button("Scan again") && button(b));
    assert(center(button("Lobby 6")).y == last.y);
    lv_obj_scroll_to_view(button(b), LV_ANIM_OFF);
    press(b);
    wifi_keyboard();
    assert(button("Scan again") && button(b));
    press(b);
    assert(label_on(settings_screen, "8-63 characters or 64 hex digits"));
    tap_private('x');
    tap_private('x');
    press("Erase");
    press("ABC");
    tap_private('Q');
    tap_private(' ');
    press("123");
    tap_private('7');
    tap_private('#');
    tap_private('"');
    press("More");
    tap_private('~');
    tap_private('\\');
    const char *draft = "xQ 7#\"~\\";
    assert(!label_on(settings_screen, draft) && label_on(settings_screen, "8 characters entered"));
    press("Show");
    lv_obj_t *revealed = label_on(settings_screen, draft);
    assert(button("Hide") && private_touch && revealed && lv_obj_is_visible(revealed));
    press("Erase");
    assert(strlen(lv_label_get_text(revealed)) == strlen(draft) - 1);
    tap_private('\\');
    assert(device_settings_save_brightness(72));
    step(120);
    assert(button("Hide") && label_on(settings_screen, draft));
    press("Hide");
    assert(button("Show") && !label_on(settings_screen, draft));
    test_settings_write_error = ESP_FAIL;
    press("Connect");
    assert(private_touch && label_on(settings_screen, "Could not save network"));
    test_settings_write_error = ESP_OK;
    press("Connect");
    step(120);
    assert(!private_touch && test_wifi_matches(draft));
    assert(device_wifi_saved()->channel == 11 && device_wifi_saved()->bssid[5] == 6);
    assert(label_on(settings_screen, "Connecting..."));
    test_wifi_finish(NET_BAD_PASSWORD);
    step(120);
    assert(label_on(settings_screen, "Check password"));
    press("Change password");
    press("Show");
    tap_private('x');
    press("Cancel");
    assert(!private_touch && button("Change password") && test_wifi_matches(draft));
    press("Change password");
    assert(button("Show") && !button("Hide"));
    assert(label_on(settings_screen, "8-63 characters or 64 hex digits"));
    char hex[65];
    memset(hex, 'a', 64);
    hex[64] = 0;
    for (unsigned i = 0; i < 63; ++i) tap_private(hex[i]);
    tap_private('z');
    press("Connect");
    assert(private_touch && label_on(settings_screen, "64 characters must be hexadecimal"));
    press("Erase");
    press("Show");
    tap_private('a');
    lv_obj_t *preview = label_on(settings_screen, hex);
    assert(preview);
    lv_obj_t *viewport = lv_obj_get_parent(preview);
    assert(lv_obj_get_scroll_x(viewport) > 0 && !lv_obj_get_scroll_right(viewport));
    lv_point_t mid = center(viewport);
    swipe(mid.x - 100, mid.y, mid.x + 100, mid.y);
    assert(lv_obj_get_scroll_right(viewport) > 0);
    press("Erase");
    assert(!lv_obj_get_scroll_right(viewport));
    tap_private('a');
    press("Connect");
    step(120);
    assert(!private_touch && test_wifi_matches(hex));
    test_wifi_finish(NET_ASSOCIATED);
    step(120);
    assert(label_on(settings_screen, "Connected, waiting for IP"));
    test_wifi_finish(NET_ONLINE);
    step(120);
    assert(label_on(settings_screen, "IP 192.0.2.8   Channel 11"));
    s->channel = 1;
    ++s->generation;
    step(120);
    assert(label_on(settings_screen, "IP 192.0.2.8   Channel 1"));
    assert(label_on(settings_screen, "MAC 02:88:AA:BB:CC:DD"));
    screenshot_pixels("wifi-connected.ppm", framebuffer);
    press("Disconnect");
    reboot();
    assert(!device_wifi_enabled());
    press_side(1150);
    open_wifi_settings();
    press("Resume Wi-Fi");
    step(120);
    assert(device_wifi_enabled() && test_wifi_matches(hex));
    test_settings_backend_reset();
    reboot();
}

static void wifi_hidden(void)
{
    press_side(1150);
    open_wifi_settings();
    assert_inside_display(button("Find network"));
    assert_inside_display(button("Hidden network"));
    assert_settings_row(button("Find network"));
    assert_settings_row(button("Hidden network"));
    assert_footer_button("Back");
    screenshot_pixels("wifi-choices.ppm", framebuffer);
    press("Hidden network");
    assert(private_touch && label_on(settings_screen, "2.4 GHz   WPA2 Personal"));
    assert(!button("Show") && !button("Hide"));
    assert_footer_button("Cancel");
    assert_footer_button("Next");
    assert_keyboard_grid(lv_obj_get_parent(button("Erase")), false);
    screenshot_pixels("wifi-hidden-empty.ppm", framebuffer);
    press("Next");
    assert(label_on(settings_screen, "Enter the network name"));
    tap_private('a');
    press("Next");
    assert(label_on(settings_screen, "Password"));
    assert_footer_button("Back");
    assert_footer_button("Connect");
    tap_private('z');
    assert_footer_button("Cancel");
    press("Erase");
    assert_footer_button("Back");
    tap_private('z');
    press("Cancel");
    assert(label_on(settings_screen, "\"a\""));
    press("Erase");
    // A settings refresh must preserve the empty edit, not refill the name.
    assert(device_settings_save_brightness(73));
    step(120);
    assert(label_on(settings_screen, "Enter the exact name (SSID)"));
    press("Next");
    assert(label_on(settings_screen, "Enter the network name"));
    press("Cancel");
    assert(!private_touch && !device_wifi_saved());

    press("Hidden network");
    tap_private(' ');
    press("ABC");
    tap_private('T');
    press("abc");
    for (const char *p = "able"; *p; ++p) tap_private(*p);
    press("123");
    tap_private('#');
    tap_private('7');
    tap_private(' ');
    assert(label_on(settings_screen, "\" Table#7 \""));
    screenshot_pixels("wifi-hidden-name.ppm", framebuffer);
    for (unsigned i = 0; i < 22; ++i) tap_private('1');
    tap_private(' ');
    tap_private('9');
    assert(label_on(settings_screen, "Full. Erase to change"));
    const char *name = " Table#7 1111111111111111111111 ";
    assert(strlen(name) == 32);
    press("Next");
    assert(private_touch && label_on(settings_screen, name));
    assert(label_on(settings_screen, "8-63 characters or 64 hex digits"));
    tap_private('z');
    press("Cancel");
    press("Next");
    assert(label_on(settings_screen, "8-63 characters or 64 hex digits"));
    const char *draft = " testonly ";
    for (const char *p = draft; *p; ++p) tap_private(*p);
    assert(!label_on(settings_screen, draft));
    press("Show");
    assert(label_on(settings_screen, draft));
    test_settings_write_error = ESP_FAIL;
    press("Connect");
    assert(private_touch && !device_wifi_saved() && label_on(settings_screen, "Could not save network"));
    assert(label_on(settings_screen, draft));
    test_settings_write_error = ESP_OK;
    press("Connect");
    step(120);
    assert(!private_touch && test_wifi_matches(draft));
    reboot();
    const wifi_network_t *saved = device_wifi_saved();
    assert(saved && saved->hidden && !saved->open && !strcmp(saved->ssid, name));
    assert(!saved->channel && !memcmp(saved->bssid, (uint8_t[6]){0}, 6));
    assert(test_wifi_matches(draft));
    press_side(1150);
    open_wifi_settings();
    test_wifi_finish(NET_ONLINE);
    test_wifi_radio()->channel = 6;
    step(120);
    assert(label_on(settings_screen, "IP 192.0.2.8   Channel 6"));
    press("Change password");
    assert(label_on(settings_screen, "8-63 characters or 64 hex digits"));
    press("Cancel");
    press("Hidden network");
    assert(label_on(settings_screen, "Enter the exact name (SSID)"));
    tap_private('b');
    press("Next");
    press("Back");
    press("Cancel");
    assert(!private_touch && !strcmp(device_wifi_saved()->ssid, name) && test_wifi_matches(draft));

    // Shortening the name must clear the old suffix in the fixed-size
    // profile. The whole field travels to other trusted group members.
    press("Hidden network");
    tap_private('a');
    tap_private('b');
    tap_private('c');
    press("Next");
    press("Back");
    press("Erase");
    press("Erase");
    press("Next");
    for (const char *p = draft; *p; ++p) tap_private(*p);
    press("Connect");
    step(120);
    const char short_name[33] = "a";
    assert(!private_touch && !memcmp(device_wifi_saved()->ssid, short_name, sizeof(short_name)));
    test_settings_backend_reset();
    reboot();
}

static void wifi_member(bool approve_request)
{
    press_side(1150);
    press("Groups");
    press("Create");
    press("Back");
    ui_peer_t joiner = {0};
    tracker_group_t *g = &joiner.group;
    group_io_t io = {.ctx = g, .send = test_radio_broadcast, .store = ui_peer_store};
    assert(group_init(g, 0x321abc, io, NULL, NULL, 0));
    test_radio_connect(g);
    group_discover(g, true);
    step(3000);
    assert(group_join(g, device_group()->saved.id));
    test_pair_guest(g);
    step(1200);
    assert(label_on(button("Groups"), "Join request"));
    press("Groups");
    press("Join");
    assert(button("Deny") && button("Enter code") && !g->saved.id);
    lv_obj_t *warning = label_on(settings_screen,
        "Only approve a tracker\nyou trust. It gets group\nWi-Fi passwords and can\napprove other trackers.");
    assert(warning && lv_obj_get_style_text_font(warning, 0) == MTG_FONT_BODY);
    if (!approve_request) {
        press("Deny");
        step(2000);
        assert(!g->saved.id && device_pair_status()->state == PAIR_TRUSTED);
    } else {
        press("Enter code");
        assert(private_touch && strlen(test_pair_code()) == 8);
        assert(!button("Show") && !button("Hide"));
        tap_private('1');
        press("Cancel");
        assert(!private_touch && button("Enter code") && button("Deny"));
        press("Enter code");
        assert(label_on(settings_screen, "0 of 8 digits"));
        assert_keyboard_grid(lv_obj_get_parent(button("Erase")), true);
        for (unsigned i = 0; i < 8; ++i) tap_private(test_pair_code()[i]);
        assert(!label_on(settings_screen, test_pair_code()));
        // Expire this request during a press. Even a renewed request from
        // the same device may not inherit the approval or the typed digits.
        lv_point_t held = center(button("Approve"));
        finger_down(held.x, held.y);
        test_radio_disconnect();
        step(5500);
        test_radio_connect(g);
        step(1200);
        finger_up();
        step(120);
        assert(!private_touch && !g->saved.id && device_pair_status()->state == PAIR_REQUEST);
        press("Join");
        press("Enter code");
        assert(label_on(settings_screen, "0 of 8 digits"));
        for (unsigned i = 0; i < 8; ++i) tap_private(test_pair_code()[i]);
        press("Approve");
        step(6000);
        assert(!private_touch && g->saved.id == device_group()->saved.id);
    }
    test_settings_backend_reset();
    reboot();
}

static void wifi_transfer_priority(void)
{
    assert(device_group_create());
    connect_transfer_peer(&peer, 0x123456);
    assert(tracker_add_marker(&peer.model.active, "Stun", MARK_COUNTER));
    assert(transfer_edit(&peer.tx, false));
    advance_transfers(3000);
    press_side(1150);
    open_wifi_settings();
    press("Find network");
    wifi_status_t *s = test_wifi_radio();
    s->count = 1;
    s->aps[0] = (wifi_network_t){.ssid = "Table", .bssid = {2,0,0,1,2,3}, .channel = 1};
    test_wifi_finish(NET_OFF);
    step(120);
    press("Table");
    tap_private('q');
    lv_point_t key = center(button("w"));
    finger_down(key.x, key.y);
    assert(transfer_send(&peer.tx, &stun) == TX_OK);
    advance_transfers(500);
    finger_up();
    assert_offer("From 000000123456", "Stun ×1");
    tap_offer("Receive");
    advance_transfers(3000);
    assert_offer_closed(settings_screen);
    assert(private_touch && label_on(settings_screen, "1 character entered"));
    press("Cancel");
    assert(!private_touch && !device_wifi_saved());
    test_settings_backend_reset();
}

static void test_wifi_matrix(void)
{
    assert_fresh();
    wifi_standalone();
    wifi_hidden();
    wifi_member(false);
    wifi_member(true);
    wifi_transfer_priority();
    puts("Wi-Fi discovery, hidden networks, private entry, connection states, Join decisions and Receive passed");
}
