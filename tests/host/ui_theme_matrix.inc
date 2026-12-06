// The real catalog is used everywhere except while this test selects a seed
// fixture for the default ID. Widget creation and palette changes run normally.
static const mtg_theme_colors_t *test_theme_seed;
mtg_theme_colors_t __real_mtg_theme_colors(mtg_theme_id_t id);
mtg_theme_colors_t __wrap_mtg_theme_colors(mtg_theme_id_t id)
{
    return test_theme_seed && id == MTG_THEME_DEFAULT ? *test_theme_seed : __real_mtg_theme_colors(id);
}

static double panel_light(lv_color_t color)
{
    uint16_t rgb = lv_color_to_u16(color);
    double channels[] = {(rgb >> 11) / 31.0, ((rgb >> 5) & 63) / 63.0, (rgb & 31) / 31.0};
    for (unsigned i = 0; i < 3; ++i) {
        double c = channels[i];
        channels[i] = c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
    }
    return 0.2126 * channels[0] + 0.7152 * channels[1] + 0.0722 * channels[2];
}

static unsigned unreadable_pairs;

static void check_contrast(const char *theme, const char *role, lv_color_t ink, lv_color_t ground)
{
    double a = panel_light(ink), b = panel_light(ground);
    double ratio = (fmax(a, b) + 0.05) / (fmin(a, b) + 0.05);
    if (ratio < 4.5) {
        fprintf(stderr, "%s: %s contrast %.4f on RGB565 (%04x on %04x)\n",
                theme, role, ratio, lv_color_to_u16(ink), lv_color_to_u16(ground));
        ++unreadable_pairs;
    }
}

typedef struct {
    lv_obj_t *section, *labels[4];
    lv_obj_t *plain, *primary, *accent, *edit, *ability, *row, *selected;
} theme_controls_t;

static void check_theme_button(const char *name, lv_obj_t *button, lv_color_t expected_ink,
                               lv_color_t normal, lv_color_t pressed)
{
    for (unsigned held = 0; held < 2; ++held) {
        if (held) lv_obj_add_state(button, LV_STATE_PRESSED);
        lv_color_t ink = lv_obj_get_style_text_color(lv_obj_get_child(button, 0), 0);
        lv_color_t fill = lv_obj_get_style_bg_color(button, 0);
        assert(lv_color_eq(ink, expected_ink) && lv_color_eq(fill, held ? pressed : normal));
        check_contrast(name, held ? "held action" : "action", ink, fill);
    }
    lv_obj_remove_state(button, LV_STATE_PRESSED);
}

static void check_theme_controls(const theme_controls_t *ui, const char *name)
{
    mtg_palette_t p = mtg_palette();
    const lv_color_t section_inks[] = {p.title, p.text, p.accent, p.muted};
    const char *roles[] = {"section title", "section body", "section number", "section caption"};
    lv_color_t ground = lv_obj_get_style_bg_color(ui->section, 0);
    assert(lv_color_eq(ground, p.focused));
    for (unsigned i = 0; i < 4; ++i) {
        lv_color_t ink = lv_obj_get_style_text_color(ui->labels[i], 0);
        assert(lv_color_eq(ink, section_inks[i]));
        check_contrast(name, roles[i], ink, ground);
        check_contrast(name, roles[i], ink, p.background);
    }
    const lv_color_t battery[] = {p.battery_mint, p.battery_amber, p.battery_red};
    for (unsigned i = 0; i < 3; ++i) {
        check_contrast(name, "battery on play", battery[i], ground);
        check_contrast(name, "battery on page", battery[i], p.background);
    }
    check_theme_button(name, ui->plain, p.text, p.surface, p.surface_pressed);
    mtg_edit_actions_update(ui->plain, ui->primary, false);
    assert(label_on(ui->plain, "Back") && lv_obj_has_state(ui->primary, LV_STATE_DISABLED));
    assert(lv_color_eq(lv_obj_get_style_bg_color(ui->primary, 0), p.background));
    assert(lv_color_eq(lv_obj_get_style_border_color(ui->primary, 0), p.muted));
    assert(lv_color_eq(lv_obj_get_style_text_color(label_on(ui->primary, "Save"), 0), p.muted));
    check_contrast(name, "disabled action", p.muted, p.background);
    mtg_edit_actions_update(ui->plain, ui->primary, true);
    assert(label_on(ui->plain, "Cancel") && !lv_obj_has_state(ui->primary, LV_STATE_DISABLED));
    check_theme_button(name, ui->primary, p.on_accent, p.accent, p.accent_pressed);
    check_theme_button(name, ui->accent, p.action_ink, p.surface, p.surface_pressed);
    // An unselected row shows title-independent accent ink even on a clean
    // page. Selection and disabling must replace both lines together.
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *label = lv_obj_get_child(ui->row, i);
        lv_obj_t *chosen = lv_obj_get_child(ui->selected, i);
        assert(lv_color_eq(lv_obj_get_style_text_color(label, 0), i ? p.action_ink : p.text));
        assert(lv_color_eq(lv_obj_get_style_text_color(chosen, 0), p.on_accent));
        mtg_button_disable(ui->row);
        assert(lv_color_eq(lv_obj_get_style_text_color(label, 0), p.muted));
        lv_obj_remove_state(ui->row, LV_STATE_DISABLED);
    }
    assert(!section_expanded(ABILITIES));
    lv_color_t inactive = lv_obj_get_style_bg_color(panel(ABILITIES), 0);
    for (unsigned held = 0; held < 2; ++held) {
        if (held) lv_obj_add_state(ui->ability, LV_STATE_PRESSED);
        lv_color_t fill = lv_obj_get_style_bg_color(ui->ability, 0);
        lv_color_t title = lv_obj_get_style_text_color(lv_obj_get_child(ui->ability, 0), 0);
        lv_color_t border = lv_obj_get_style_border_color(ui->ability, 0);
        assert(lv_color_eq(fill, inactive) && lv_obj_get_style_bg_opa(ui->ability, 0) == LV_OPA_COVER);
        assert(lv_color_eq(title, p.title) && lv_color_eq(border, p.accent));
        assert(lv_obj_get_style_border_width(ui->ability, 0) > 0 &&
               lv_obj_get_style_border_opa(ui->ability, 0) == LV_OPA_COVER);
        check_contrast(name, "ability pill title", title, fill);
        check_contrast(name, "ability pill border against fill", border, fill);
        check_contrast(name, "ability pill border against expanded section", border, ground);
    }
    lv_obj_remove_state(ui->ability, LV_STATE_PRESSED);
    check_theme_button(name, ui->edit, p.title, p.surface, p.surface_pressed);
    assert(lv_color_eq(lv_obj_get_style_border_color(ui->edit, 0), p.title));
}

static void check_narrow_footer(lv_obj_t *page)
{
    lv_obj_t *panel = lv_obj_create(page);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, MTG_SCREEN_SIZE - 1, MTG_SCREEN_SIZE);
    lv_obj_update_layout(panel);
    lv_obj_t *left = mtg_footer_action(panel, "Back", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, NULL, 0);
    lv_obj_t *right = mtg_footer_action(panel, "Save", MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, NULL, 0);
    lv_obj_update_layout(panel);
    int width = lv_obj_get_content_width(panel);
    assert(lv_obj_get_x(left) == mtg_action_inset(width));
    assert(lv_obj_get_x(right) + lv_obj_get_width(right) == width - lv_obj_get_x(left));
    assert(lv_obj_get_x(right) - lv_obj_get_x(left) - lv_obj_get_width(left) == MTG_ACTION_GAP);
    assert(abs(lv_obj_get_width(left) - lv_obj_get_width(right)) <= 1);
    lv_area_t hit, face;
    lv_obj_get_click_area(left, &hit);
    lv_obj_get_coords(left, &face);
    assert(face.y1 - hit.y1 <= MTG_ROW_GAP);
    lv_obj_delete(panel);
}

static void test_theme_matrix(void)
{
    static const mtg_theme_colors_t mono = {
        .background = 0x000000, .accent = 0xffffff, .title = 0xffffff, .surface_tint = 0xffffff,
    };
    mtg_theme_id_t citrus = theme_named("Citrus");
    mtg_theme_select(citrus);
    test_theme_seed = &mono;
    mtg_theme_select(MTG_THEME_DEFAULT);
    mtg_palette_t p = mtg_palette();
    assert(lv_color_eq(p.title, p.text) && lv_color_eq(p.accent, p.text));

    // Keep these same live widgets from the monochrome source through every
    // switch. A recolor implementation that guesses roles from RGB loses them.
    lv_obj_t *page = mtg_screen_create();
    check_narrow_footer(page);
    theme_controls_t ui = {.section = lv_obj_create(page)};
    mtg_style_section(ui.section, true, false);
    const mtg_text_role_t roles[] = {MTG_SECTION_TITLE, MTG_HEADING, MTG_SECTION_NUMBER, MTG_CAPTION};
    for (unsigned i = 0; i < 4; ++i) {
        mtg_label_box_t box = mtg_label_box(ui.section, 0, 0, 160, 50, roles[i], true);
        ui.labels[i] = box.label;
    }
    lv_obj_update_layout(page);
    ui.plain = mtg_footer_action(page, "Cancel", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, NULL, 0);
    ui.primary = mtg_footer_action(page, "Save", MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, NULL, 0);
    ui.accent = mtg_action(page, "Goblin", 0, 0, 160, 60, MTG_ACTION_ACCENT_TEXT, NULL, 0);
    ui.ability = mtg_action(page, "Flying", 0, 0, 160, 60, MTG_ACTION_ABILITY, NULL, 0);
    ui.row = mtg_value_row(page, "Theme", "Current", 0, 0, 160, 60, false, NULL, 0);
    ui.selected = mtg_value_row(page, "Theme", "Selected", 0, 0, 160, 60, true, NULL, 0);
    ui.edit = mtg_section_button(page, false);
    check_theme_controls(&ui, "identical white inks");

    test_theme_seed = NULL;
    mtg_theme_select(citrus);
    p = mtg_palette();
    assert(!lv_color_eq(p.title, p.text) && !lv_color_eq(p.title, p.accent) && !lv_color_eq(p.text, p.accent));
    check_theme_controls(&ui, mtg_theme_name(citrus));
    for (unsigned id = 0; id < MTG_THEME_COUNT; ++id) {
        mtg_theme_select(id);
        check_theme_controls(&ui, mtg_theme_name(id));
        // Power uses the primary and plain button inks above for its bolts.
        // Every shipped palette must also make the saving choice brighter.
        p = mtg_palette();
        assert(panel_light(p.accent) > panel_light(p.surface));
    }

    static const struct { const char *name; mtg_theme_colors_t colors; } fixtures[] = {
        {"dark low contrast", {0x171421, 0x191623, 0x24232a, 0x282333}},
        {"light low contrast", {0xf9eed9, 0xe9ddcb, 0xfaefdf, 0xf2dfd6}},
        {"midtone gray", {0x767676, 0x747474, 0x777577, 0x787878}},
        // RGB565 rounding makes the focused backing the limiting surface.
        {"saturated magenta", {0xf908f9, 0x257a4a, 0xe82ffc, 0xe9cf17}},
    };
    for (unsigned i = 0; i < sizeof(fixtures) / sizeof(*fixtures); ++i) {
        mtg_theme_select(citrus);
        test_theme_seed = &fixtures[i].colors;
        mtg_theme_select(MTG_THEME_DEFAULT);
        check_theme_controls(&ui, fixtures[i].name);
    }
    test_theme_seed = NULL;
    mtg_theme_select(citrus);
    mtg_theme_select(MTG_THEME_DEFAULT);
    lv_obj_delete(page);
    assert(!unreadable_pairs);
    printf("Theme roles and RGB565 contrast passed for %u catalog palettes and synthetic seeds.\n", MTG_THEME_COUNT);
}
