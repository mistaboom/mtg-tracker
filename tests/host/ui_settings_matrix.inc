// Driven through the firmware's LVGL pointer and side-key input, with its NVS
// and panel backends fault-injected by the host. Each run starts at factory state.
static void settings_matrix_row(mtg_theme_id_t theme)
{
    const char *name = mtg_theme_name(theme);
    lv_obj_t *row = button(name);
    assert(row);
    lv_obj_t *list = lv_obj_get_parent(row);
    for (unsigned attempt = 0; attempt <= lv_obj_get_child_count(list); ++attempt) {
        lv_point_t point = center(row);
        lv_area_t area;
        lv_obj_get_coords(list, &area);
        if (point.y >= area.y1 + 4 && point.y <= area.y2 - 4) {
            tap(point.x, point.y);
            assert_preview(theme);
            return;
        }
        // Move by one or two rows, with a pause before release to stop momentum.
        int sign = point.y > area.y2 ? -1 : 1;
        int middle = (area.y1 + area.y2) / 2;
        finger_down(point.x, middle - sign * 45);
        finger_move(point.x, middle + sign * 45);
        step(150);
        finger_up();
        step(180);
    }
    fprintf(stderr, "Theme row could not be reached by touch: %s\n", name);
    assert(false);
}

static void settings_matrix_candidate(mtg_theme_family_t family, mtg_theme_id_t id)
{
    open_theme_family(family);
    if (button("Save")) {
        if (device_settings_get().theme_id == id) return;
        press("Cancel");
    }
    settings_matrix_row(id);
}

static void settings_matrix_preview(mtg_theme_family_t family, unsigned index)
{
    unsigned count = mtg_theme_family_size(family);
    mtg_theme_id_t id = mtg_theme_family_at(family, index);
    mtg_palette_t palette = mtg_palette_for(id);
    assert_preview(id);
    char position[12];
    snprintf(position, sizeof(position), "%u/%u", index + 1, count);
    assert_inside_display(label_on(settings_screen, position));
    assert_inside_display(button("<"));
    assert_inside_display(button(">"));
    const struct { const char *text; lv_color_t ink; } labels[] = {
        {mtg_theme_name(id), palette.title}, {mtg_theme_detail(id), palette.muted}, {position, palette.muted},
        {"<", palette.text}, {">", palette.text}, {"Cancel", palette.text}, {"Save", palette.on_accent}
    };
    for (unsigned i = 0; i < sizeof(labels) / sizeof(*labels); ++i) {
        lv_obj_t *label = label_on(settings_screen, labels[i].text);
        assert(label && lv_obj_is_visible(label));
        assert(lv_color_eq(lv_obj_get_style_text_color(label, 0), labels[i].ink));
        lv_point_t text_size;
        lv_text_get_size(&text_size, labels[i].text, lv_obj_get_style_text_font(label, 0),
                         lv_obj_get_style_text_letter_space(label, 0), 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
        assert(text_size.x <= lv_obj_get_width(label));
    }
    lv_refr_now(display);
    assert(framebuffer[MTG_SCREEN_SIZE * 12 + MTG_SCREEN_SIZE / 2] == lv_color_to_u16(palette.background));
    lv_area_t bounds;
    lv_obj_get_coords(button("Save"), &bounds);
    assert(framebuffer[(bounds.y1 + 8) * MTG_SCREEN_SIZE + (bounds.x1 + bounds.x2) / 2] ==
           lv_color_to_u16(palette.accent));
}

static void settings_matrix_navigation(const char *title, const char *action)
{
    mtg_palette_t palette = mtg_palette();
    lv_obj_t *heading = label_on(settings_screen, title);
    lv_obj_t *footer = button(action);
    assert(heading && footer);
    assert(lv_color_eq(lv_obj_get_style_text_color(heading, 0), palette.title));
    assert(lv_color_eq(lv_obj_get_style_text_color(label_on(footer, action), 0), palette.action_ink));
    assert(lv_color_eq(lv_obj_get_style_bg_color(footer, 0), palette.surface));
}

static void settings_matrix_slots(void)
{
    unsigned slots = 0;
    for (unsigned f = 0; f < MTG_FAMILY_COUNT; ++f) {
        mtg_theme_family_t family = (mtg_theme_family_t)f;
        unsigned count = mtg_theme_family_size(family);
        for (unsigned i = 0; i < count; ++i, ++slots) {
            mtg_theme_id_t saved = device_settings_get().theme_id;
            mtg_theme_id_t id = mtg_theme_family_at(family, i);
            press_side(1150);
            open_theme_family(family);
            if (button("Save")) press("Cancel");
            settings_matrix_row(id);
            settings_matrix_preview(family, i);
            press("<");
            settings_matrix_preview(family, (i + count - 1) % count);
            press(">");
            settings_matrix_preview(family, i);
            lv_point_t p = center(button("Cancel"));
            swipe(p.x, p.y, p.x - 96, p.y);
            settings_matrix_preview(family, (i + 1) % count);
            p = center(button("Save"));
            swipe(p.x, p.y, p.x + 96, p.y);
            settings_matrix_preview(family, i);
            swipe(p.x, p.y, p.x, p.y - 90);
            settings_matrix_preview(family, i);
            unsigned commits = test_settings_commits;
            press("Cancel");
            assert(test_settings_commits == commits && device_settings_get().theme_id == saved);
            settings_matrix_row(id);
            // All family positions include the cancel and commit return routes.
            test_settings_write_error = ESP_FAIL;
            if (id != saved) {
                press("Save");
                assert_preview(id);
                lv_obj_t *error = label_on(settings_screen, "Could not save theme");
                assert(error && device_settings_get().theme_id == saved);
                assert(lv_color_eq(lv_obj_get_style_text_color(error, 0), mtg_palette_for(id).text));
            }
            test_settings_write_error = ESP_OK;
            press("Save");
            assert(button("Done") && label_on(button("Theme"), mtg_theme_name(id)));
            open_theme_family(family);
            assert_preview(id);
            press("Cancel");
            settings_matrix_navigation(mtg_theme_family_name(family), "Back");
            lv_obj_t *selected = button(mtg_theme_name(id));
            assert(lv_color_eq(lv_obj_get_style_bg_color(selected, 0), mtg_palette().accent));
            press("Back");
            mtg_theme_group_t group = mtg_theme_family_group(family);
            if (group != MTG_GROUP_TOP) {
                settings_matrix_navigation(group == MTG_GROUP_MAGIC ? "Magic" : "Color harmonies", "Back");
                press("Back");
            }
            settings_matrix_navigation("Theme", "Back");
            press("Back");
            settings_matrix_navigation("Settings", "Done");
            press("Done");
            assert(lv_screen_active() == play_screen);
        }
    }
    assert(slots >= MTG_THEME_COUNT);
    printf("settings family positions: %u preview, arrow, swipe, cancel, selection and list-return journeys\n", slots);
}

static void settings_matrix_change(const mtg_theme_family_t *families, mtg_theme_id_t next)
{
    press_side(1150);
    settings_matrix_candidate(families[next], next);
    press("Save");
    assert(device_settings_get().theme_id == next && mtg_theme_current() == next && button("Done"));
    press("Done");
    assert(lv_screen_active() == play_screen);
    lv_refr_now(display);
}

static void settings_matrix_other_frames(uint16_t *reset_frame, uint16_t *coin_frame, bool capture)
{
    press_side(180);
    lv_refr_now(display);
    if (capture) memcpy(reset_frame, framebuffer, sizeof(framebuffer));
    else assert(!memcmp(reset_frame, framebuffer, sizeof(framebuffer)));
    press("Cancel");
    swipe_to_dice(panel_point(QUANTITY, 65, 50), "Coin");
    step(300);
    lv_refr_now(display);
    if (capture) memcpy(coin_frame, framebuffer, sizeof(framebuffer));
    else assert(!memcmp(coin_frame, framebuffer, sizeof(framebuffer)));
    swipe(75, 240, 340, 240);
    assert(lv_screen_active() == play_screen);
}

static void settings_matrix_themes(void)
{
    mtg_theme_family_t families[MTG_THEME_COUNT];
    for (unsigned id = 0; id < MTG_THEME_COUNT; ++id) families[id] = MTG_FAMILY_COUNT;
    for (unsigned f = 0; f < MTG_FAMILY_COUNT; ++f) {
        for (unsigned i = 0; i < mtg_theme_family_size(f); ++i) {
            mtg_theme_id_t id = mtg_theme_family_at(f, i);
            assert(mtg_theme_valid(id));
            families[id] = (mtg_theme_family_t)f;
        }
    }
    for (unsigned id = 0; id < MTG_THEME_COUNT; ++id) assert(families[id] != MTG_FAMILY_COUNT);

    uint16_t (*reference)[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE] = calloc(MTG_THEME_COUNT, sizeof(*reference));
    uint16_t *reset_frame = malloc(sizeof(framebuffer)), *coin_frame = malloc(sizeof(framebuffer));
    assert(reference && reset_frame && coin_frame);
    // The expected pixels come from a cold start with each saved palette, so
    // differences introduced by recoloring an already-rendered tree are observable.
    for (mtg_theme_id_t id = 0; id < MTG_THEME_COUNT; ++id) {
        settings_matrix_change(families, id);
        settings_matrix_other_frames(reset_frame, coin_frame, true);
        reboot();
        assert(device_settings_get().theme_id == id);
        assert_fresh();
        lv_refr_now(display);
        memcpy(reference[id], framebuffer, sizeof(framebuffer));
        settings_matrix_other_frames(reset_frame, coin_frame, false);
    }
    unsigned crossings = 0;
    // Test each pair in both directions, returning to the outer theme to start
    // the next pair. This covers any catalog size, including composite counts.
    for (unsigned outer = 0; outer < MTG_THEME_COUNT; ++outer) {
        settings_matrix_change(families, outer);
        unsigned commits = test_settings_commits;
        settings_matrix_change(families, outer);
        assert(test_settings_commits == commits && !memcmp(reference[outer], framebuffer, sizeof(framebuffer)));
        ++crossings;
        for (unsigned other = 0; other < outer; ++other) {
            mtg_theme_id_t path[] = {other, outer};
            for (unsigned step = 0; step < 2; ++step) {
                mtg_theme_id_t source = device_settings_get().theme_id, next = path[step];
                settings_matrix_change(families, next);
                if (memcmp(reference[next], framebuffer, sizeof(framebuffer)) != 0) {
                    fprintf(stderr, "Tracker recolor mismatch: %s to %s\n", mtg_theme_name(source), mtg_theme_name(next));
                    assert(false);
                }
                ++crossings;
            }
        }
    }
    assert(crossings == MTG_THEME_COUNT * MTG_THEME_COUNT);
    free(reference);
    free(reset_frame);
    free(coin_frame);
    printf("settings theme transitions: %u ordered pairs matched all 480x480 cold-rendered Tracker pixels\n", crossings);
    printf("settings themed screens: %u Reset and %u Dice frames matched their cold renders\n",
           MTG_THEME_COUNT, MTG_THEME_COUNT);
}

static void settings_matrix_slider(uint8_t value)
{
    lv_obj_t *slider = lv_obj_get_child_by_type(settings_screen, 0, &lv_slider_class);
    assert(slider);
    lv_area_t bounds;
    lv_obj_get_coords(slider, &bounds);
    int range = DEVICE_BRIGHTNESS_MAX - DEVICE_BRIGHTNESS_MIN;
    int x = bounds.x1 + ((value - DEVICE_BRIGHTNESS_MIN) * (bounds.x2 - bounds.x1) + range / 2) / range;
    tap(x, (bounds.y1 + bounds.y2) / 2);
}

static void settings_matrix_brightness(void)
{
    for (unsigned value = DEVICE_BRIGHTNESS_MIN; value <= DEVICE_BRIGHTNESS_MAX; ++value) {
        int previous = device_settings_get().brightness;
        press_side(1150);
        press("Brightness");
        assert(lv_color_eq(lv_obj_get_style_text_color(label_on(settings_screen, "Brightness"), 0),
                           mtg_palette().title));
        settings_matrix_slider(value);
        char percent[8];
        snprintf(percent, sizeof(percent), "%u%%", value);
        assert(label_on(settings_screen, percent) && test_panel_brightness == (int)value);
        assert(device_settings_get().brightness == previous);
        unsigned commits = test_settings_commits;
        press("Cancel");
        assert(test_panel_brightness == previous && test_settings_commits == commits);
        press("Brightness");
        settings_matrix_slider(value);
        press("Save");
        assert(label_on(button("Brightness"), percent));
        assert(device_settings_get().brightness == value);
        press("Done");
        reboot();
        assert(test_panel_brightness == (int)value && device_settings_get().brightness == value);
    }
    puts("settings brightness: all 91 selectable percentages previewed, canceled, saved and reloaded");
}

static void settings_matrix_immediate_footer(void)
{
    press_side(1150);
    lv_point_t row = center(button("Brightness"));
    traced_tap(row, 0, 0, 0);
    assert(button("Save"));
    lv_point_t cancel = {MTG_SCREEN_SIZE / 4, MTG_SCREEN_SIZE - MTG_SPACE_MD - MTG_MIN_TOUCH / 2};
    // Do not ask LVGL to update layout between pointer reports. A footer
    // visible on the next display scan must already be ready to accept input.
    traced_tap(cancel, 0, 0, 0);
    assert(button("Done") && button("Brightness"));
    press("Done");
}

static void settings_matrix_reset_drag(void)
{
    tap_panel(QUANTITY, 45, 36);
    assert(tracker.active.quantity == 1);
    press_side(180);
    lv_point_t from = center(button("Reset")), to = center(button("Cancel"));
    swipe(from.x, from.y, to.x, to.y);
    assert(lv_screen_active() == reset_screen && tracker.active.quantity == 1);
    swipe(to.x, to.y, from.x, from.y);
    assert(lv_screen_active() == reset_screen && tracker.active.quantity == 1);
    lv_area_t bounds;
    lv_obj_get_coords(button("Cancel"), &bounds);
    traced_tap((lv_point_t){to.x, bounds.y2 - 1}, 0, 5, 30);
    assert(lv_screen_active() == play_screen && tracker.active.quantity == 1);
    press_side(180);
    lv_obj_get_coords(button("Reset"), &bounds);
    traced_tap((lv_point_t){from.x, bounds.y2 - 1}, 0, 5, 30);
    assert_fresh();
}

typedef enum {
    SETTINGS_FROM_QUANTITY, SETTINGS_FROM_ABILITIES, SETTINGS_FROM_STATS, SETTINGS_FROM_TREASURE,
    SETTINGS_FROM_NAME, SETTINGS_FROM_ABILITY_SEARCH, SETTINGS_FROM_BASE_EDIT,
    SETTINGS_FROM_ADD_NUMBER, SETTINGS_FROM_OPTIONAL_NUMBER, SETTINGS_FROM_MARKER,
    SETTINGS_FROM_EDIT_NUMBER, SETTINGS_FROM_RESET, SETTINGS_FROM_COIN, SETTINGS_FROM_D4,
    SETTINGS_ORIGIN_COUNT
} settings_origin_t;

static lv_obj_t *settings_matrix_origin(settings_origin_t origin)
{
    reboot();
    tap_panel(QUANTITY, 40, 35);
    assert(tracker.active.quantity == 1);
    switch (origin) {
    case SETTINGS_FROM_QUANTITY: return label_on(panel(QUANTITY), "1");
    case SETTINGS_FROM_ABILITIES: focus(ABILITIES); return label_on(panel(ABILITIES), "Abilities");
    case SETTINGS_FROM_STATS: focus(STATS); tap_panel(STATS, 40, 35); return label_on(panel(STATS), "1/1");
    case SETTINGS_FROM_TREASURE:
        press_edit(QUANTITY); select_suggestion("Treasure"); return label_on(panel(QUANTITY), "Treasure");
    case SETTINGS_FROM_NAME:
        press_edit(QUANTITY); press("G"); return label_on(play_screen, "G");
    case SETTINGS_FROM_ABILITY_SEARCH:
        press_edit(ABILITIES); press("F"); return lv_obj_get_child(play_screen, 0);
    case SETTINGS_FROM_BASE_EDIT:
        press_edit(STATS); tap(200, 140); return label_on(play_screen, "1/1");
    case SETTINGS_FROM_ADD_NUMBER:
        press_edit(ABILITIES); select_suggestion("Absorb"); press("+"); return label_on(play_screen, "2");
    case SETTINGS_FROM_OPTIONAL_NUMBER:
        press_edit(QUANTITY); select_suggestion("Rabbit"); press_edit(ABILITIES);
        select_suggestion("Vanishing"); press("+"); assert(button("No number")); return label_on(play_screen, "2");
    case SETTINGS_FROM_MARKER:
        press_edit(QUANTITY); select_suggestion("Rabbit"); press_edit(ABILITIES);
        select_suggestion("Flying"); press("Flying"); return button("Add one");
    case SETTINGS_FROM_EDIT_NUMBER:
        press_edit(ABILITIES); select_suggestion("Absorb"); press("Add"); press("Absorb 1");
        press("Edit number"); press("+"); return label_on(play_screen, "2");
    case SETTINGS_FROM_RESET: press_side(180); return button("Reset");
    case SETTINGS_FROM_COIN:
    case SETTINGS_FROM_D4:
        swipe_to_dice(panel_point(QUANTITY, 65, 50), "Coin");
        if (origin == SETTINGS_FROM_COIN) return dice_heading("Coin");
        pick_one(1);
        assert_dice("d4");
        return dice_heading("d4");
    default: assert(false); return NULL;
    }
}

static void settings_matrix_origins(void)
{
    for (settings_origin_t origin = 0; origin < SETTINGS_ORIGIN_COUNT; ++origin) {
        lv_obj_t *sentinel = settings_matrix_origin(origin);
        lv_obj_t *page = lv_screen_active();
        assert(sentinel && lv_obj_is_visible(sentinel));
        tracker_record_t before = tracker.active;
        if (page == play_screen) {
            press_side(180);
            assert(lv_screen_active() == reset_screen);
            press("Cancel");
        } else {
            press_side(180); // A short press on Dice or on Reset has no transition.
        }
        assert(lv_screen_active() == page && lv_obj_is_visible(sentinel));
        assert(!memcmp(&before, &tracker.active, sizeof(before)));
        press_side(1150);
        assert(lv_screen_active() == settings_screen && button("Done"));
        press("Brightness");
        press_side(1150);
        assert(lv_screen_active() == settings_screen && button("Save"));
        int saved = device_settings_get().brightness;
        uint8_t target = saved == 56 ? 64 : 56;
        test_panel_error = ESP_FAIL;
        settings_matrix_slider(target);
        assert(label_on(settings_screen, "Could not set brightness") && test_panel_brightness == saved);
        test_panel_error = ESP_OK;
        settings_matrix_slider(target);
        assert(test_panel_brightness == target);
        lv_point_t cancel = center(button("Cancel")), save = center(button("Save"));
        swipe(save.x, save.y, cancel.x, cancel.y);
        swipe(cancel.x, cancel.y, save.x, save.y);
        assert(button("Save") && test_panel_brightness == target && device_settings_get().brightness == saved);
        test_settings_write_error = ESP_FAIL;
        press("Save");
        assert(label_on(settings_screen, "Could not save brightness") && device_settings_get().brightness == saved);
        test_settings_write_error = ESP_OK;
        test_panel_error = ESP_FAIL;
        press("Cancel");
        assert(label_on(settings_screen, "Could not restore brightness") && test_panel_brightness == target);
        test_panel_error = ESP_OK;
        press("Cancel");
        assert(test_panel_brightness == saved);
        press("Brightness");
        settings_matrix_slider(target);
        test_settings_write_error = ESP_FAIL;
        press("Save");
        test_settings_write_error = ESP_OK;
        press("Save");
        assert(device_settings_get().brightness == target && test_panel_brightness == target);

        mtg_theme_id_t previous = device_settings_get().theme_id;
        mtg_theme_id_t next = mtg_theme_family_at(MTG_FAMILY_GUILDS, 0);
        if (next == previous) next = mtg_theme_family_at(MTG_FAMILY_GUILDS, 1);
        settings_matrix_candidate(MTG_FAMILY_GUILDS, next);
        test_settings_write_error = ESP_FAIL;
        press("Save");
        assert(label_on(settings_screen, "Could not save theme") && device_settings_get().theme_id == previous);
        press("Cancel");
        settings_matrix_row(next);
        press("Save");
        assert(label_on(settings_screen, "Could not save theme"));
        test_settings_write_error = ESP_OK;
        press("Save");
        press("Done");
        assert(device_settings_get().theme_id == next);
        assert(lv_screen_active() == page && lv_obj_is_valid(sentinel) && lv_obj_is_visible(sentinel));
        assert(!memcmp(&before, &tracker.active, sizeof(before)));

        if (page == dice_screen) {
            assert_dice(origin == SETTINGS_FROM_COIN ? "Coin" : "d4");
            swipe(75, 240, 340, 240);
        }
        if (lv_screen_active() == play_screen) press_side(180);
        assert(lv_screen_active() == reset_screen);
        press_side(1150);
        press("Done");
        assert(lv_screen_active() == reset_screen);
        press("Reset");
        assert_fresh();
        reboot();
        assert(device_settings_get().theme_id == next && device_settings_get().brightness == target);
    }
    printf("settings origins: %u distinct Tracker, editor, Reset and Dice views passed side-key, error, retry and return journeys\n",
           SETTINGS_ORIGIN_COUNT);
}

static void test_settings_matrix(void)
{
    assert_fresh();
    settings_matrix_immediate_footer();
    settings_matrix_reset_drag();
    settings_matrix_slots();
    settings_matrix_themes();
    settings_matrix_brightness();
    settings_matrix_origins();

    // Simulate power loss before Cancel or Retry. A failed commit must leave
    // both saved preferences intact when the next session reads them back.
    device_settings_t old = device_settings_get();
    unsigned target = old.brightness == 25 ? 70 : 25;
    press_side(1150);
    press("Brightness");
    settings_matrix_slider(target);
    test_settings_write_error = ESP_FAIL;
    press("Save");
    assert(label_on(settings_screen, "Could not save brightness"));
    test_settings_write_error = ESP_OK;
    reboot();
    assert(test_panel_brightness == old.brightness && device_settings_get().theme_id == old.theme_id);
    mtg_theme_id_t candidate = mtg_theme_family_at(MTG_FAMILY_TRIADIC, 0);
    if (candidate == old.theme_id) candidate = mtg_theme_family_at(MTG_FAMILY_TRIADIC, 1);
    press_side(1150);
    settings_matrix_candidate(MTG_FAMILY_TRIADIC, candidate);
    test_settings_write_error = ESP_FAIL;
    press("Save");
    assert(label_on(settings_screen, "Could not save theme"));
    test_settings_write_error = ESP_OK;
    reboot();
    assert(test_panel_brightness == old.brightness && device_settings_get().theme_id == old.theme_id);
}
