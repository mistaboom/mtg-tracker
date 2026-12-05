// Drive the real service timer and rendered RGB565 pixels, including partial
// repaints where a vanished bolt or bar must expose the original screen.
static void battery_frame(battery_source_t source, int percent, battery_kind_t kind, unsigned bars, const char *name)
{
    static bool low;
    simulated_battery = battery_indicator(&low, source, percent);
    assert(simulated_battery.kind == kind && simulated_battery.bars == bars);
    step(100);
    lv_refr_now(display);
    if (name) screenshot_pixels(name, framebuffer);
    if (kind == BATTERY_HIDDEN) return;

    mtg_palette_t p = mtg_palette();
    uint16_t ink = lv_color_to_u16(kind == BATTERY_CRITICAL ? p.battery_red :
        kind == BATTERY_LOW || kind == BATTERY_PAUSED ? p.battery_amber : p.battery_mint);
    assert(framebuffer[15 * MTG_SCREEN_SIZE + 49] == ink);
    assert(framebuffer[15 * MTG_SCREEN_SIZE + 71] == ink);
    for (unsigned i = 0; i < 5; ++i) {
        unsigned start = 15 * MTG_SCREEN_SIZE + 52 + 3 * i;
        assert((framebuffer[start] == ink) == (i < bars));
        assert((framebuffer[start + 1] == ink) == (i < bars));
        assert(framebuffer[start + 2] != ink);
    }
    assert((framebuffer[16 * MTG_SCREEN_SIZE + 39] == ink) == (kind == BATTERY_CHARGING));
}

static void test_battery_matrix(void)
{
    static uint16_t original[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    static uint16_t strip[128 * MTG_SCREEN_SIZE];
    lv_display_set_buffers(display, strip, NULL, sizeof(strip), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_add_event_cb(display, round_dice_test_area, LV_EVENT_INVALIDATE_AREA, NULL);
    battery_frame(BATTERY_ABSENT, -1, BATTERY_HIDDEN, 0, "battery-hidden.ppm");
    memcpy(original, framebuffer, sizeof(original));
    unsigned children = lv_obj_get_child_count(lv_layer_sys());
    battery_frame(BATTERY_ACTIVE, 100, BATTERY_CHARGING, 5, "battery-five.ppm");
    // Golden RGB565 footprint captured before sharing the bolt artwork.
    // Include the terminal, antialiased corners, all bars and transparent gaps.
    uint32_t hash = 2166136261u;
    for (int y = 8; y <= 23; ++y)
        for (int x = 37; x <= 71; ++x)
            hash = (hash ^ framebuffer[y * MTG_SCREEN_SIZE + x]) * 16777619u;
    assert(hash == 0xde79373du);
    lv_obj_t *mark = lv_obj_get_child(lv_layer_sys(), -1);
    assert_inside_display(mark);
    for (int y = 0; y < MTG_SCREEN_SIZE; ++y) {
        for (int x = 0; x < MTG_SCREEN_SIZE; ++x) {
            int i = y * MTG_SCREEN_SIZE + x;
            if (x < 37 || x > 71 || y < 8 || y > 23) assert(original[i] == framebuffer[i]);
            else {
                lv_point_t point = {x, y};
                assert(!lv_indev_search_obj(lv_layer_sys(), &point));
            }
        }
    }
    unsigned before = flush_count;
    step(500);
    assert(flush_count == before);
    battery_frame(BATTERY_UNPLUGGED, 5, BATTERY_CRITICAL, 0, "battery-critical.ppm");
    battery_frame(BATTERY_UNPLUGGED, 9, BATTERY_LOW, 1, "battery-low.ppm");
    before = flush_count;
    battery_frame(BATTERY_IDLE, 9, BATTERY_PAUSED, 1, NULL); // Different state, identical pixels.
    assert(flush_count == before);
    battery_frame(BATTERY_IDLE, 0, BATTERY_PAUSED, 0, "battery-paused-empty.ppm");
    battery_frame(BATTERY_ABSENT, -1, BATTERY_HIDDEN, 0, NULL);
    assert(!memcmp(original, framebuffer, sizeof(original)));

    battery_frame(BATTERY_ACTIVE, 5, BATTERY_CHARGING, 1, "battery-one.ppm");
    finger_down(340, 240);
    finger_move(142, 242);
    assert(lv_obj_get_x(play_screen) < 0);
    battery_frame(BATTERY_ACTIVE, 5, BATTERY_CHARGING, 1, "battery-swipe.ppm");
    finger_move(40, 242);
    finger_up();
    step(250);
    assert(lv_screen_active() == dice_screen);
    battery_frame(BATTERY_ACTIVE, 21, BATTERY_CHARGING, 2, "battery-dice.ppm");
    press_side(1150);
    assert(lv_screen_active() == settings_screen);
    battery_frame(BATTERY_ACTIVE, 48, BATTERY_CHARGING, 3, "battery-settings.ppm");
    swipe(240, 320, 240, 170);
    step(500);
    check_settings_viewport(true, false);
    battery_frame(BATTERY_DONE, 98, BATTERY_FULL, 5, "battery-full.ppm");
    stage_update(43);
    battery_frame(BATTERY_ACTIVE, 80, BATTERY_CHARGING, 4, "battery-dialog.ppm");
    assert(update_ui_active());
    tap_offer("Next power-on");
    assert(!update_ui_active());
    battery_frame(BATTERY_IDLE, 54, BATTERY_PAUSED, 3, "battery-paused.ppm");
    assert(lv_obj_get_child_count(lv_layer_sys()) == children + 1);

    assert(device_settings_save_theme(MTG_THEME_BLACKOUT_LOTUS));
    assert(device_settings_save_font(MTG_FONT_MONOSPACE));
    reboot();
    assert(mtg_theme_current() == MTG_THEME_BLACKOUT_LOTUS && mtg_font_current() == MTG_FONT_MONOSPACE);
    battery_frame(BATTERY_ACTIVE, 100, BATTERY_CHARGING, 5, "battery-blackout.ppm");
    press_side(1150);
    open_wifi_settings();
    press("Hidden network");
    assert(private_touch);
    battery_frame(BATTERY_ACTIVE, 100, BATTERY_CHARGING, 5, "battery-keyboard.ppm");
    press("Cancel");
    assert(!private_touch);
    puts("Battery placement, touch pass-through, partial redraws, swipe, Dice, Settings, dialog and Blackout Lotus passed");
}
