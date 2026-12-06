// Driven through the firmware's LVGL pointer and side-key input, with its NVS
// and panel backends fault-injected by the host. Each run starts at factory state.
#include "fonts/font_faces.h"

static void open_wifi_settings(void)
{
    lv_obj_scroll_to_view(button("Wi-Fi"), LV_ANIM_OFF);
    press("Wi-Fi");
}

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
        press("Back");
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
    assert(lv_obj_get_style_text_font(label_on(button("<"), "<"), 0) == &mtg_font_40);
    assert(lv_obj_get_style_text_font(label_on(button(">"), ">"), 0) == &mtg_font_40);
    bool saved = id == device_settings_get().theme_id;
    const struct { const char *text; lv_color_t ink; } labels[] = {
        {mtg_theme_name(id), palette.title}, {mtg_theme_detail(id), palette.muted}, {position, palette.muted},
        {"<", palette.text}, {">", palette.text}, {saved ? "Back" : "Cancel", palette.text},
        {"Save", saved ? palette.muted : palette.on_accent}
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
    uint16_t fill = framebuffer[(bounds.y1 + MTG_SPACE_XS) * MTG_SCREEN_SIZE + (bounds.x1 + bounds.x2) / 2];
    assert(fill == lv_color_to_u16(saved ? palette.background : palette.accent));
}

static void settings_matrix_navigation(const char *title, const char *action)
{
    lv_obj_t *heading = label_on(settings_screen, title);
    assert(heading);
    assert_footer_button(action);
    assert(lv_obj_get_style_text_font(heading, 0) == mtg_font_face(mtg_font_current(), 32));
    assert(lv_color_eq(lv_obj_get_style_text_color(heading, 0), mtg_palette().title));
}

static void assert_settings_row(lv_obj_t *row)
{
    lv_area_t bounds;
    lv_obj_get_coords(row, &bounds);
    assert(bounds.x1 == MTG_PAGE_INSET && bounds.x2 == MTG_SCREEN_SIZE - MTG_PAGE_INSET - 1);
    assert(lv_area_get_height(&bounds) >= MTG_MIN_TOUCH);
}

static int distance_from_background(uint16_t pixel)
{
    uint16_t bg = lv_color_to_u16(mtg_palette().background);
    return abs((pixel >> 11) - (bg >> 11)) +
           abs(((pixel >> 5) & 63) - ((bg >> 5) & 63)) +
           abs((pixel & 31) - (bg & 31));
}

static void check_settings_edge(const lv_area_t *viewport, bool top, bool clipped)
{
    // At either scroll limit the opposite edge now cuts an interior row.
    lv_obj_t *list = lv_obj_get_parent(button("Brightness"));
    int edge = top ? viewport->y1 : viewport->y2;
    lv_area_t row = {0};
    for (unsigned i = 0; i < lv_obj_get_child_count(list); ++i) {
        lv_obj_get_coords(lv_obj_get_child(list, i), &row);
        if (row.y1 <= edge && edge <= row.y2) break;
    }
    assert(row.y1 <= edge && edge <= row.y2);
    int visible = top ? row.y2 - edge + 1 : edge - row.y1 + 1;
    assert(visible > 2 && visible <= lv_area_get_height(&row));
    assert((visible < lv_area_get_height(&row)) == clipped);

    // Sample the flat part of the button, clear of its rounded ends and text.
    // At an open edge the surface should fade toward the page background.
    int x = row.x1 + MTG_MIN_TOUCH, direction = top ? 1 : -1;
    uint16_t outer_pixel = framebuffer[(edge + direction) * MTG_SCREEN_SIZE + x];
    if (clipped) {
        int depth = LV_MIN(top ? lv_obj_get_scroll_top(list) : lv_obj_get_scroll_bottom(list), MTG_SPACE_MD);
        assert(visible > depth);
        int middle = edge + direction * (depth / 2);
        uint16_t middle_pixel = framebuffer[middle * MTG_SCREEN_SIZE + x];
        int inner = edge + direction * depth;
        uint16_t inner_pixel = framebuffer[inner * MTG_SCREEN_SIZE + x];
        assert(distance_from_background(outer_pixel) < distance_from_background(middle_pixel));
        assert(distance_from_background(middle_pixel) < distance_from_background(inner_pixel));
        assert(inner_pixel == lv_color_to_u16(mtg_palette().surface));
    } else {
        assert(outer_pixel == lv_color_to_u16(mtg_palette().surface));
    }
}

static void check_settings_viewport(bool more_above, bool more_below)
{
    lv_refr_now(display);
    lv_area_t viewport, done;
    lv_obj_get_coords(lv_obj_get_parent(button("Brightness")), &viewport);
    lv_obj_get_coords(button("Done"), &done);
    assert(viewport.y1 == MTG_LIST_TOP);
    assert(done.y1 - viewport.y2 - 1 == MTG_SPACE_SM);
    assert_settings_row(button("Brightness"));
    assert_settings_row(button("Wi-Fi"));
    assert_settings_row(button("Power"));
    assert_settings_row(button("Update"));
    assert_settings_row(button("Storage"));
    check_settings_edge(&viewport, true, more_above);
    check_settings_edge(&viewport, false, more_below);
}

static void check_list_clipping(void)
{
    // Only the intersection with the enclosing panel moves.
    lv_obj_t *clip = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(clip);
    lv_obj_set_pos(clip, 30, 25);
    lv_obj_set_size(clip, 100, 100);
    lv_obj_t *list = mtg_action_list(clip, 20, 30, 150, 150);
    lv_obj_set_size(lv_obj_create(list), 50, 500);
    lv_obj_update_layout(clip);
    unsigned before = region_requests;
    lv_obj_scroll_to_y(list, 10, LV_ANIM_OFF);
    assert(region_requests == before + 1);
    assert(last_region.x1 == 50 && last_region.x2 == 129);
    assert(last_region.y1 == 55 && last_region.y2 == 124);

    lv_obj_set_hidden(clip, true);
    lv_obj_scroll_to_y(list, 20, LV_ANIM_OFF);
    lv_obj_set_hidden(clip, false);
    lv_obj_set_x(clip, 500);
    lv_obj_update_layout(clip);
    lv_obj_scroll_to_y(list, 30, LV_ANIM_OFF);
    lv_obj_t *inactive = lv_obj_create(NULL);
    lv_obj_set_parent(clip, inactive);
    lv_obj_set_x(clip, 0);
    lv_obj_update_layout(clip);
    lv_obj_scroll_to_y(list, 40, LV_ANIM_OFF);
    assert(lv_obj_get_scroll_y(list) == 40);
    assert(region_requests == before + 1);
    lv_obj_delete(inactive);
}

static void check_list_drag_limits(lv_obj_t *list)
{
    lv_obj_t *screen = lv_screen_active();
    int end = lv_obj_get_scroll_bottom(list);
    // Crossing the top of the viewport while still in range tracks every pixel.
    finger_down(240, 130);
    finger_move(240, 100);
    finger_move(240, 70);
    assert(lv_obj_get_scroll_y(list) == 60);
    finger_move(240, 76);
    assert(lv_obj_get_scroll_y(list) == 54);
    step(150);
    finger_up();
    lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);

    // Cross each content limit in one sample, keep pulling past it, then
    // reverse slightly while still outside the viewport. No lift is needed.
    finger_down(240, 300);
    finger_move(240, 250);
    finger_move(240, 60);
    assert(lv_obj_get_scroll_y(list) == end);
    finger_move(240, 30);
    assert(lv_obj_get_scroll_y(list) == end);
    unsigned before = region_requests;
    finger_move(240, 36);
    assert(lv_obj_get_scroll_y(list) == end - 6);
    assert_list_presented(list, before);
    finger_move(240, 410);
    assert(lv_obj_get_scroll_y(list) == 0);
    finger_move(240, 430);
    assert(lv_obj_get_scroll_y(list) == 0);
    finger_move(240, 424);
    assert(lv_obj_get_scroll_y(list) == 6);
    step(150);
    finger_up();
    assert(lv_screen_active() == screen && lv_obj_get_scroll_y(list) == 6);

    // A quick release in range should still coast.
    finger_down(240, 240);
    finger_move(240, 210);
    int released = lv_obj_get_scroll_y(list);
    finger_up();
    step(500);
    assert(lv_obj_get_scroll_y(list) > released && lv_obj_get_scroll_y(list) <= end);
    lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
}

static void check_new_list_defaults(void)
{
    // A different viewport and content height, with no screen-specific handlers.
    // Run the same pointer journey here and on the Settings menu below.
    lv_obj_t *list = mtg_action_list(lv_layer_top(), 130, 120, 220, 210);
    lv_obj_set_size(lv_obj_create(list), 180, 315);
    lv_obj_update_layout(list);
    assert(lv_obj_get_scroll_bottom(list) == 105);
    check_list_drag_limits(list);
    lv_obj_delete(list);
}

static void settings_matrix_scroll(void)
{
    press_side(1150);
    assert_footer_button("Done");
    int pinned = center(button("Done")).y;
    assert(center(button("Theme")).y < center(button("Font")).y);
    assert(center(button("Font")).y < center(button("Groups")).y);
    check_settings_viewport(false, true);
    lv_obj_t *list = lv_obj_get_parent(button("Brightness"));
    check_list_drag_limits(list);
    unsigned before = region_requests;
    swipe(240, 320, 240, 170);
    step(500);
    assert_list_presented(list, before);
    check_settings_viewport(true, false);
    int bottom = center(button("Wi-Fi")).y;
    assert(bottom < pinned && center(button("Done")).y == pinned);
    ++test_wifi_radio()->generation;
    update.view.state = UPDATE_DOWNLOADING;
    update.view.progress = 31;
    step(150);
    assert_label_shown(settings_screen, "Firmware update 31%", true);
    lv_obj_t *progress = label_on(settings_screen, "Firmware update 31%");
    list = lv_obj_get_parent(button("Wi-Fi"));
    lv_area_t title_bounds, progress_bounds, list_bounds;
    lv_obj_get_coords(label_on(settings_screen, "Settings"), &title_bounds);
    lv_obj_get_coords(progress, &progress_bounds);
    lv_obj_get_coords(list, &list_bounds);
    assert(title_bounds.y2 < progress_bounds.y1 && progress_bounds.y2 < list_bounds.y1);
    check_settings_viewport(true, false);
    assert(center(button("Wi-Fi")).y == bottom && center(button("Done")).y == pinned);
    screenshot_pixels("settings-menu-progress.ppm", framebuffer);
    update.view.state = UPDATE_IDLE;
    update.view.progress = -1;
    press("Wi-Fi");
    press("Back");
    assert(center(button("Wi-Fi")).y == bottom);
    press("Power");
    press("Back");
    assert(center(button("Wi-Fi")).y == bottom);
    press("Done");
    press_side(1150);
    assert(center(button("Wi-Fi")).y == bottom);
    check_settings_viewport(true, false);
    list = lv_obj_get_parent(button("Wi-Fi"));
    // Keep enough of each clipped row visible to sample through the fade.
    lv_obj_scroll_to_y(list, MTG_SPACE_MD / 2, LV_ANIM_OFF);
    check_settings_viewport(true, true);
    screenshot_pixels("settings-menu-middle.ppm", framebuffer);
    swipe(240, 170, 240, 320);
    step(500);
    check_settings_viewport(false, true);
    assert(center(button("Done")).y == pinned);

    // Animated motion continues to request regions without a pressed finger.
    // Once settled, ordinary invalidation must leave the display mode alone.
    before = region_requests;
    lv_obj_scroll_to_y(list, MTG_ROW_STEP, LV_ANIM_ON);
    step(1000);
    assert(region_requests > before + 1 && lv_obj_get_scroll_y(list) == MTG_ROW_STEP);
    before = region_requests;
    lv_obj_invalidate(list);
    step(100);
    assert(region_requests == before);
    lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
    press("Done");
}

static void assert_font_choices(uint8_t selected)
{
    assert_settings_actions(selected != device_settings_get().font_id);
    mtg_palette_t palette = mtg_palette();
    for (uint8_t id = 0; id < MTG_FONT_COUNT; ++id) {
        const char *name = mtg_font_name(id);
        lv_obj_t *row = button(name);
        assert(row && lv_obj_is_visible(row));
        assert_settings_row(row);
        assert(lv_color_eq(lv_obj_get_style_bg_color(row, 0),
                           id == selected ? palette.accent : palette.surface));
        lv_obj_t *labels[] = {label_on(row, name), label_on(row, "0123456789")};
        for (unsigned i = 0; i < 2; ++i) {
            lv_obj_t *label = labels[i];
            assert(label && lv_obj_is_visible(label));
            lv_color_t ink = id == selected ? palette.on_accent : i ? palette.action_ink : palette.text;
            assert(lv_color_eq(lv_obj_get_style_text_color(label, 0), ink));
            const lv_font_t *face = lv_obj_get_style_text_font(label, 0);
            assert(face == mtg_font_face(id, 24) || face == mtg_font_face(id, 32));
            lv_point_t size;
            lv_text_get_size(&size, lv_label_get_text(label), face, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
            assert(size.x <= lv_obj_get_width(label) && size.y <= lv_obj_get_height(row) / 2);
        }
    }
}

static void check_font_sizing(uint8_t id)
{
    press_edit(QUANTITY);
    assert(lv_obj_get_style_text_font(label_on(button("W"), "W"), 0) == mtg_font_face(id, 32));
    // Heart-Piercer Manticore and Heartwood leave a tall grid with a hyphen
    // and a letter. The numeric face lacks W.
    press("H");
    while (strcmp(picker_heading(), "Heart")) {
        size_t n = strlen(picker_heading());
        assert(n < 5);
        char key[2] = {"HEART"[n], 0};
        press(key);
    }
    const lv_font_t *letter = lv_obj_get_style_text_font(label_on(button("W"), "W"), 0);
    assert(letter == lv_obj_get_style_text_font(label_on(button("-"), "-"), 0));
    lv_font_glyph_dsc_t glyph;
    assert(lv_font_get_glyph_dsc(letter, &glyph, 'W', 0) && !glyph.is_placeholder);
    press("Cancel");

    assert(tracker_set_base_stats(&tracker.active, 1, 1));
    assert(tracker_shift_stats(&tracker.active, 2, 2));
    tracker_ui_refresh();
    focus(STATS);
    assert(lv_obj_get_style_text_font(label_on(panel(STATS), "3/3"), 0) == mtg_font_face(id, 136));

    // The total must keep at least the original 88 px across all families.
    // A longer counter flag must also fit without horizontal scrolling.
    assert(tracker_shift_stats(&tracker.active, 19, 19));
    tracker_ui_refresh();
    assert_stats(22, 22);
    lv_obj_t *total = stat_total();
    assert(lv_obj_get_style_text_font(total, 0)->line_height >= mtg_font_face(id, 88)->line_height);
    assert(tracker_shift_stats(&tracker.active, 79, 79));
    tracker_ui_refresh();
    hold_control(button(MTG_SYMBOL_COUNTER));
    lv_obj_t *labels[] = {stat_total(), label_on(panel(STATS), "Counter"), label_on(panel(STATS), "+100/+100")};
    for (unsigned i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i) {
        lv_obj_t *label = labels[i];
        assert(label && lv_obj_is_visible(label));
        lv_point_t size;
        lv_text_get_size(&size, lv_label_get_text(label), lv_obj_get_style_text_font(label, 0),
                         0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
        assert(size.x <= lv_obj_get_width(label) && size.y <= lv_obj_get_height(label));
    }
    finger_up();
    reset_tracker();

    // Hiding Name unlocks the larger single-digit pair in every family.
    press_edit(QUANTITY);
    press("None");
    lv_obj_t *pair = label_on(play_screen, "0/0");
    assert(pair && lv_obj_get_style_text_font(pair, 0) == mtg_font_face(id, 192));
    assert_inside_display(pair);

    // Without Name, both remaining sections sit on a screen edge. Check
    // their collapsed placeholders and populated labels in every family.
    assert_compact_center(panel(0), "Abilities");
    tap_panel(0, 50, 50);
    assert_compact_center(panel(1), "Power / Toughness");
    assert(tracker_set_base_stats(&tracker.active, 2, 2));
    assert(tracker_add_marker(&tracker.active, "Flying", MARK_ABILITY));
    tracker_ui_refresh();
    assert_compact_center(panel(1), "2/2");
    tap_panel(1, 50, 50);
    assert_compact_center(panel(0), "Flying");
    reset_tracker();
}

static void settings_matrix_fonts(void)
{
    // Visit every face and leave the default active for the palette matrix.
    assert(device_settings_get().font_id == MTG_FONT_DEFAULT);
    for (unsigned i = 1; i <= MTG_FONT_COUNT; ++i) {
        uint8_t id = (MTG_FONT_DEFAULT + i) % MTG_FONT_COUNT;
        uint8_t saved = device_settings_get().font_id;
        press_side(1150);
        assert(label_on(button("Font"), mtg_font_name(saved)));
        press("Font");
        assert_font_choices(saved);
        if (i == 1) screenshot_pixels("settings-fonts.ppm", framebuffer);
        unsigned commits = test_settings_commits;
        press(mtg_font_name(id));
        assert_font_choices(id);
        press(mtg_font_name(saved));
        assert_font_choices(saved);
        press("Save");
        assert_font_choices(saved);
        press(mtg_font_name(id));
        press("Cancel");
        assert(test_settings_commits == commits && device_settings_get().font_id == saved);
        press("Font");
        assert_font_choices(saved);
        press(mtg_font_name(id));
        test_settings_write_error = ESP_FAIL;
        press("Save");
        assert_label_shown(settings_screen, "Could not save font", true);
        assert_font_choices(id);
        assert(device_settings_get().font_id == saved && mtg_font_current() == saved);
        test_settings_write_error = ESP_OK;
        press("Save");
        assert(label_on(button("Font"), mtg_font_name(id)));
        assert(device_settings_get().font_id == id && mtg_font_current() == id);
        press("Done");
        reboot();
        assert(device_settings_get().font_id == id && mtg_font_current() == id);
        check_font_sizing(id);
    }
    puts("Settings scrolling and all font previews, cancellation, failed writes, retry and reload passed");
}

static void change_font_over_current_page(uint8_t id)
{
    lv_obj_t *page = lv_screen_active();
    press_side(1150);
    press("Font");
    press(mtg_font_name(id));
    press("Save");
    press("Done");
    assert(lv_screen_active() == page && mtg_font_current() == id);
}

static void assert_current_family(lv_obj_t *label)
{
    assert(label && lv_obj_is_visible(label));
    const lv_font_t *font = lv_obj_get_style_text_font(label, 0);
    const unsigned sizes[] = {16, 24, 32, 40, 48, 64, 80, 88, 136, 192};
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(*sizes); ++i)
        if (font == mtg_font_face(mtg_font_current(), sizes[i])) return;
    assert(false);
}

static void settings_matrix_font_returns(void)
{
    press_edit(QUANTITY);
    press("G");
    change_font_over_current_page(MTG_FONT_CRIMSON_PRO);
    assert(!strcmp(picker_heading(), "G"));
    assert_current_family(label_on(play_screen, "G"));
    assert_current_family(label_on(button("O"), "O"));
    assert_footer_button("Cancel");
    press("O");
    press("B");
    assert(!strcmp(picker_heading(), "Goblin"));
    press("Cancel");

    press_edit(ABILITIES);
    select_suggestion("Absorb");
    tap(240, 140);
    change_font_over_current_page(MTG_FONT_MONASPACE_KRYPTON);
    assert_current_family(label_on(play_screen, "Absorb"));
    assert_current_family(label_on(play_screen, "2"));
    assert_footer_button("Add");
    assert(!tracker.active.used);
    tap(240, 140);
    press("Add");
    assert_current_family(label_on(play_screen, "Absorb 3"));

    press_edit(STATS);
    tap(140, 140);
    change_font_over_current_page(MTG_FONT_MONOSPACE);
    assert_current_family(label_on(play_screen, "Base stats"));
    assert_current_family(label_on(play_screen, "1/1"));
    assert_footer_button("Save");
    assert(!tracker.active.base_power && !tracker.active.base_toughness);
    press("Save");
    assert(tracker.active.base_power == 1 && tracker.active.base_toughness == 1);

    press(MTG_SYMBOL_COUNTER);
    tap(140, 140);
    change_font_over_current_page(MTG_FONT_MONASPACE_KRYPTON);
    assert_current_family(label_on(play_screen, "Stat counters"));
    assert_current_family(label_on(play_screen, "+1/+1"));
    assert_footer_button("Save");
    press("Cancel");
    assert_stats(1, 1);
    hold_control(button(MTG_SYMBOL_COUNTER));
    assert_current_family(label_on(panel(STATS), "Counter"));
    finger_up();
    step(1250);

    press_side(180);
    change_font_over_current_page(MTG_FONT_CRIMSON_PRO);
    assert_current_family(label_on(quick_screen, "Quick Token"));
    assert_footer_button("Reset");
    press("Cancel");
    assert(tracker.active.used && tracker.active.base_power == 1);

    // Only the upright wall label changes family. Compare the actual frame
    // outside the old and new label bounds, including every engraved face.
    swipe_to_dice(panel_point(STATS, 65, 50), "Coin");
    static uint16_t before[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    for (unsigned die = 0; die < DICE_COUNT; ++die) {
        if (die) pick_one(1);
        const char *name = dice_catalog[die].label;
        assert_dice(name);
        for (unsigned i = 0; i < MTG_FONT_COUNT; ++i) {
            lv_obj_t *label = dice_heading(name);
            assert_current_family(label);
            lv_area_t old, now;
            lv_obj_get_coords(label, &old);
            memcpy(before, framebuffer, sizeof(before));
            change_font_over_current_page((mtg_font_current() + 1) % MTG_FONT_COUNT);
            lv_refr_now(display);
            assert_dice(name);
            assert_current_family(label);
            assert(lv_color_eq(lv_obj_get_style_text_color(label, 0), mtg_palette().text));
            lv_obj_get_coords(label, &now);
            assert(now.x1 == old.x1 && now.x2 == old.x2);
            unsigned changed = 0;
            for (int y = 0; y < MTG_SCREEN_SIZE; ++y) {
                for (int x = 0; x < MTG_SCREEN_SIZE; ++x) {
                    int pixel = y * MTG_SCREEN_SIZE + x;
                    if (before[pixel] == framebuffer[pixel]) continue;
                    assert(x >= now.x1 && x <= now.x2);
                    assert(y >= LV_MIN(old.y1, now.y1) && y <= LV_MAX(old.y2, now.y2));
                    ++changed;
                }
            }
            assert(changed);
        }
    }
    for (int i = 1; i < DICE_COUNT; ++i) pick_one(-1);
    change_font_over_current_page(MTG_FONT_DEFAULT);
    swipe(75, 240, 340, 240);
    reset_tracker();
}

// Check the actual panel colors too. A correctly styled label can still
// disappear behind a sibling, a clipped list or a stale preview.
static void assert_rendered_ink(lv_obj_t *obj, lv_color_t color)
{
    lv_area_t bounds;
    lv_obj_get_coords(obj, &bounds);
    uint16_t ink = lv_color_to_u16(color);
    for (int y = LV_MAX(0, bounds.y1); y <= LV_MIN(MTG_SCREEN_SIZE - 1, bounds.y2); ++y)
        for (int x = LV_MAX(0, bounds.x1); x <= LV_MIN(MTG_SCREEN_SIZE - 1, bounds.x2); ++x)
            if (rgb565_distance(framebuffer[y * MTG_SCREEN_SIZE + x], ink) <= 6) return;
    fprintf(stderr, "Missing menu color %04x in %s\n", ink, mtg_theme_name(mtg_theme_current()));
    assert(false);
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
            if (button("Save")) press("Back");
            settings_matrix_row(id);
            settings_matrix_preview(family, i);
            press("<");
            settings_matrix_preview(family, (i + count - 1) % count);
            press(">");
            settings_matrix_preview(family, i);
            lv_point_t p = center(button(id == saved ? "Back" : "Cancel"));
            swipe(p.x, p.y, p.x - 96, p.y);
            settings_matrix_preview(family, (i + 1) % count);
            p = center(button("Save"));
            swipe(p.x, p.y, p.x + 96, p.y);
            settings_matrix_preview(family, i);
            swipe(p.x, p.y, p.x, p.y - 90);
            settings_matrix_preview(family, i);
            unsigned commits = test_settings_commits;
            press(id == saved ? "Back" : "Cancel");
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
            if (id != saved) {
                assert(button("Done") && label_on(button("Theme"), mtg_theme_name(id)));
                open_theme_family(family);
            } else assert(test_settings_commits == commits);
            assert_preview(id);
            press("Back");
            settings_matrix_navigation(mtg_theme_family_name(family), "Back");
            lv_obj_t *selected = button(mtg_theme_name(id));
            assert_settings_row(selected);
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
            // Inspect the real menu with each saved palette, including those
            // where multiple roles happen to share one color.
            mtg_palette_t palette = mtg_palette();
            lv_obj_t *row = button("Theme");
            assert(lv_color_eq(lv_obj_get_style_bg_color(row, 0), palette.surface));
            assert(lv_color_eq(lv_obj_get_style_text_color(label_on(row, mtg_theme_name(id)), 0),
                               palette.action_ink));
            char frame[48];
            snprintf(frame, sizeof(frame), "settings-palette-%u.ppm", (unsigned)id);
            lv_refr_now(display);
            assert_rendered_ink(label_on(settings_screen, "Settings"), palette.title);
            assert_rendered_ink(row, palette.surface);
            assert_rendered_ink(label_on(row, mtg_theme_name(id)), palette.action_ink);
            screenshot_pixels(frame, framebuffer);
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
    mtg_theme_family_t family = families[next];
    settings_matrix_candidate(family, next);
    bool changed = device_settings_get().theme_id != next;
    press("Save");
    if (!changed) {
        assert_preview(next);
        press("Back");
        press("Back");
        if (mtg_theme_family_group(family) != MTG_GROUP_TOP) press("Back");
        press("Back");
    }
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
        uint8_t previous = device_settings_get().brightness;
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
        assert_settings_actions(value != previous);
        press(value == previous ? "Back" : "Cancel");
        assert(test_panel_brightness == previous && test_settings_commits == commits);
        press("Brightness");
        settings_matrix_slider(value);
        press(value == previous ? "Back" : "Save");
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
    lv_point_t back = {MTG_SCREEN_SIZE / 4, MTG_SCREEN_SIZE - MTG_FOOTER_INSET - MTG_ACTION_HEIGHT / 2};
    // Do not ask LVGL to update layout between pointer reports. A footer
    // visible on the next display scan must already be ready to accept input.
    traced_tap(back, 0, 0, 0);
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
    assert(lv_screen_active() == quick_screen && tracker.active.quantity == 1);
    swipe(to.x, to.y, from.x, from.y);
    assert(lv_screen_active() == quick_screen && tracker.active.quantity == 1);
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
        press_edit(ABILITIES); select_suggestion("Absorb"); tap(240, 140); return label_on(play_screen, "2");
    case SETTINGS_FROM_OPTIONAL_NUMBER:
        press_edit(QUANTITY); select_suggestion("Rabbit"); press_edit(ABILITIES);
        select_suggestion("Vanishing"); tap(240, 140); assert(button("No number")); return label_on(play_screen, "2");
    case SETTINGS_FROM_MARKER:
        press_edit(QUANTITY); select_suggestion("Rabbit"); press_edit(ABILITIES);
        select_suggestion("Flying"); press("Flying"); tap(240, 140); return label_on(play_screen, "2");
    case SETTINGS_FROM_EDIT_NUMBER:
        press_edit(ABILITIES); select_suggestion("Absorb"); press("Add"); press("Absorb 1");
        tap(240, 140); return label_on(play_screen, "2");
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
            assert(lv_screen_active() == quick_screen);
            press("Cancel");
        } else if (page == quick_screen) {
            press_side(180);
            assert(lv_screen_active() == play_screen);
            press_side(180);
            sentinel = button("Reset");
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
        assert(lv_screen_active() == quick_screen);
        press_side(1150);
        press("Done");
        assert(lv_screen_active() == quick_screen);
        press("Reset");
        assert_fresh();
        reboot();
        assert(device_settings_get().theme_id == next && device_settings_get().brightness == target);
    }
    printf("settings origins: %u distinct Tracker, editor, Reset and Dice views passed side-key, error, retry and return journeys\n",
           SETTINGS_ORIGIN_COUNT);
}

static void storage_row(const char *name)
{
    lv_obj_scroll_to_view(button(name), LV_ANIM_OFF);
    step(100);
    press(name);
}

static void settings_matrix_storage(void)
{
    quick_preset_t rows[QUICK_CHOICES];
    tracker_record_t treasure = {.mode = TRACK_NONCREATURE, .name = "Treasure", .quantity = 3};
    assert(quick_history_remember(&treasure, NULL));
    wifi_network_t ap = {.ssid = "Storage test", .channel = 1, .bssid = {1}, .open = true};
    assert(device_wifi_connect(&ap, ""));
    assert(device_settings_save_brightness(40));
    assert(tracker_adjust(&tracker, 2) && device_tracker_save(false));
    press_side(180);
    press("Treasure");
    assert(button("Replace"));
    press_side(1150);
    storage_row("Storage");
    screenshot_pixels("storage.ppm", framebuffer);
    assert(lv_obj_has_state(button("Forget group"), LV_STATE_DISABLED));
    storage_row("Clear Quick Token history");
    press("Cancel");
    assert(quick_history_choices(rows) == 1);
    storage_row("Clear Quick Token history");
    test_settings_write_error = ESP_FAIL;
    press("Clear");
    assert(label_on(settings_screen, "Could not clear history") && quick_history_choices(rows) == 1);
    test_settings_write_error = ESP_OK;
    step(400);
    press("Clear");
    assert(label_on(settings_screen, "History cleared") && tracker.active.quantity == 2);
    press("Back");
    press("Done");
    // Settings covered a pending Replace. Clearing history must remove both
    // the old row and the ability to confirm that stale selection.
    assert(button("Reset") && !button("Replace") && !button("Treasure"));
    press("Cancel");
    press_side(1150);
    storage_row("Storage");
    storage_row("Reset preferences");
    press("Cancel");
    assert(test_panel_brightness == 40);
    storage_row("Reset preferences");
    test_settings_write_error = ESP_FAIL;
    press("Reset");
    assert(test_panel_brightness == 40 && button("Cancel"));
    test_settings_write_error = ESP_OK;
    step(400);
    press("Reset");
    assert(test_panel_brightness == DEVICE_BRIGHTNESS_MAX && device_wifi_saved());
    storage_row("Clear Wi-Fi networks");
    press("Clear");
    assert(!device_wifi_saved());
    assert(device_group_create());
    step(200);
    press("Back");
    press("Done");
    swipe_to_transfers();
    press_side(180);
    assert(button("Select all counters"));
    press_side(1150);
    storage_row("Storage");
    storage_row("Forget group");
    press("Forget");
    assert(!device_group()->saved.id);
    press("Back");
    press("Done");
    assert(lv_screen_active() == play_screen);
    assert(device_wifi_connect(&ap, "") && device_group_create());
    assert(quick_history_remember(&treasure, NULL));
    assert(device_settings_save_brightness(40));
    step(200);
    press_side(1150);
    storage_row("Storage");
    storage_row("Factory reset");
    screenshot_pixels("storage-factory.ppm", framebuffer);
    press("Cancel");
    assert(tracker.active.quantity == 2 && device_group()->saved.id);
    storage_row("Factory reset");
    unsigned before = test_restarts;
    update.view.state = UPDATE_DEFERRED;
    press("Erase");
    assert(label_on(settings_screen, "Finish updates and try again") && test_restarts == before);
    update.view.state = UPDATE_IDLE;
    transfer_t *t = device_transfers();
    transfer_phase_t phase = t->saved.phase;
    t->saved.phase = TRANSFER_ACCEPTED;
    assert(device_factory_reset() && test_restarts == before);
    t->saved.phase = phase;
    test_settings_write_error = ESP_FAIL;
    step(400);
    press("Erase");
    assert(label_on(settings_screen, "Reset failed. Retry") && test_restarts == before);
    test_settings_write_error = ESP_OK;
    step(400);
    press("Erase");
    assert(test_restarts == before + 1);
    reboot();
    assert_fresh();
    assert(!device_group()->saved.id && !device_wifi_saved());
    assert(!quick_history_choices(rows));
    assert(test_panel_brightness == DEVICE_BRIGHTNESS_MAX);
}

static void test_settings_matrix(void)
{
    assert_fresh();
    settings_matrix_storage();
    check_list_clipping();
    check_new_list_defaults();
    settings_matrix_scroll();
    settings_matrix_fonts();
    settings_matrix_font_returns();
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
