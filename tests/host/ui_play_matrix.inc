// Exercise rendered controls through LVGL's pointer and hit testing. Run as
// mtg_ui_smoke --matrix-play. The keyboard graph includes prefixes reachable
// only by erasing an automatic completion and empty/short final result pages.
typedef struct {
    keyboard_t input;
    size_t parent;
    char via; // 0 = Erase/Undo, otherwise the actual keyboard key.
} play_matrix_node_t;

static struct {
    play_matrix_node_t *nodes;
    size_t count, capacity;
    unsigned cancels, selections, keys, pages, pixels, back, previews, reviews;
    const vocabulary_t *selected;
    unsigned action;
} play_matrix;

static const char *matrix_select(const vocabulary_t *entry, unsigned action)
{
    play_matrix.selected = entry;
    play_matrix.action = action;
    ++play_matrix.selections;
    return NULL;
}

static void matrix_cancel(void) { ++play_matrix.cancels; }

static void matrix_hit(lv_obj_t *target)
{
    assert(target);
    lv_point_t point = center(target);
    if (!lv_obj_is_visible(target)) fprintf(stderr, "Hidden control [%s] at %ld,%ld\n",
        lv_label_get_text(lv_obj_get_child(target, 0)), (long)point.x, (long)point.y);
    assert(lv_obj_is_visible(target));
    assert(point.x >= 0 && point.y >= 0 && point.x < MTG_SCREEN_SIZE && point.y < MTG_SCREEN_SIZE);
    assert(lv_indev_search_obj(lv_screen_active(), &point) == target);
    finger = point;
    touching = true;
    lv_indev_read(touch);
    touching = false;
    lv_indev_read(touch);
}

static void matrix_click(const char *label)
{
    lv_obj_t *target = button(label);
    if (!target) fprintf(stderr, "Missing matrix button [%s] on [%s]\n", label, picker_heading());
    assert(target && !lv_obj_has_state(target, LV_STATE_DISABLED));
    matrix_hit(target);
}

// Search for actual text ink inside the clipped label, clear of the control's
// border and rounded corners. This catches blank labels despite valid objects.
static void matrix_button_ink(lv_obj_t *target)
{
    lv_obj_t *label = lv_obj_get_child(target, 0);
    assert(label && lv_obj_check_type(label, &lv_label_class));
    lv_area_t bounds, area;
    lv_obj_get_coords(target, &bounds);
    lv_obj_get_coords(label, &area);
    int mid_x = (bounds.x1 + bounds.x2) / 2, mid_y = (bounds.y1 + bounds.y2) / 2;
    lv_point_t hits[] = {
        {mid_x, mid_y}, {bounds.x1 + 1, mid_y}, {bounds.x2 - 1, mid_y},
        {mid_x, bounds.y1 + 1}, {mid_x, bounds.y2 - 1},
    };
    for (unsigned i = 0; i < sizeof(hits) / sizeof(*hits); ++i)
        assert(lv_indev_search_obj(lv_screen_active(), &hits[i]) == target);
    area.x1 = LV_MAX(area.x1, bounds.x1 + 3);
    area.x2 = LV_MIN(area.x2, bounds.x2 - 3);
    area.y1 = LV_MAX(area.y1, bounds.y1 + 2);
    area.y2 = LV_MIN(area.y2, bounds.y2 - 2);
    assert(area.x1 >= 0 && area.y1 >= 0 && area.x2 < MTG_SCREEN_SIZE && area.y2 < MTG_SCREEN_SIZE);
    uint16_t bg = lv_color_to_u16(lv_obj_get_style_bg_color(target, 0));
    uint16_t fg = lv_color_to_u16(lv_obj_get_style_text_color(label, 0));
    unsigned contrast = rgb565_distance(fg, bg);
    assert(contrast);
    unsigned ink = 0;
    for (int y = area.y1; y <= area.y2 && ink < 3; ++y)
        for (int x = area.x1; x <= area.x2 && ink < 3; ++x) {
            uint16_t pixel = framebuffer[y * MTG_SCREEN_SIZE + x];
            if (pixel != bg) ink += 2 * rgb565_distance(pixel, fg) < contrast;
        }
    if (ink < 3) fprintf(stderr, "No painted text in [%s]\n", lv_label_get_text(label));
    assert(ink >= 3);
    ++play_matrix.pixels;
}

static void matrix_painted_controls(void)
{
    lv_obj_t *screen = lv_screen_active();
    lv_refr_now(display);
    unsigned n = lv_obj_get_child_count(screen);
    for (unsigned i = 0; i < n; ++i) {
        lv_obj_t *target = lv_obj_get_child(screen, i);
        if (lv_obj_check_type(target, &lv_button_class)) matrix_button_ink(target);
    }
}

static bool matrix_same(const keyboard_t *a, const keyboard_t *b)
{
    return a->preview == b->preview && !strcmp(a->typed, b->typed) &&
           !memcmp(a->auto_filled, b->auto_filled, strlen(a->typed));
}

static void matrix_add_node(keyboard_t input, size_t parent, char via)
{
    for (size_t i = 0; i < play_matrix.count; ++i)
        if (matrix_same(&input, &play_matrix.nodes[i].input)) return;
    if (play_matrix.count == play_matrix.capacity) {
        play_matrix.capacity = play_matrix.capacity ? 2 * play_matrix.capacity : 128;
        play_matrix.nodes = realloc(play_matrix.nodes, play_matrix.capacity * sizeof(*play_matrix.nodes));
        assert(play_matrix.nodes);
    }
    play_matrix.nodes[play_matrix.count++] = (play_matrix_node_t){input, parent, via};
}

// "Q" occurs as both a creature suggestion and a keyboard key on one page.
static lv_obj_t *matrix_keyboard_control(const char *text, bool in_grid)
{
    lv_obj_t *screen = lv_screen_active();
    lv_obj_update_layout(screen);
    for (unsigned i = 0; i < lv_obj_get_child_count(screen); ++i) {
        lv_obj_t *child = lv_obj_get_child(screen, i);
        if (lv_obj_check_type(child, &lv_button_class) && (lv_obj_get_y(child) >= MTG_KEY_TOP) == in_grid &&
            label_on(child, text)) return child;
    }
    return NULL;
}

static void matrix_key(char key)
{
    if (!key) { matrix_click(button("Undo") ? "Undo" : "Erase"); return; }
    char label[2] = {(char)toupper((unsigned char)key), 0};
    matrix_hit(matrix_keyboard_control(key == ' ' ? "Space" : label, true));
}

static void matrix_replay(size_t node)
{
    if (!node) {
        keyboard_open(lv_screen_active(), "Catalog", play_matrix.nodes[0].input.pool, matrix_select, matrix_cancel);
        return;
    }
    matrix_replay(play_matrix.nodes[node].parent);
    matrix_key(play_matrix.nodes[node].via);
}

static void matrix_heading(const keyboard_t *input)
{
    assert(!strcmp(picker_heading(), *input->typed ? input->typed : "Catalog"));
    assert(button("Cancel"));
    if (input->preview) assert(button("Undo") && button(input->preview->name) && !button("More"));
    else assert(button("Erase") || (!*input->typed && button("First page")));
}

static void matrix_option(const keyboard_t *input, const vocabulary_t *entry)
{
    unsigned possible = input->pool.actions_for(entry);
    unsigned selects = play_matrix.selections;
    matrix_hit(matrix_keyboard_control(entry->name, false));
    if (!(possible & (possible - 1))) {
        if (play_matrix.selections != selects + 1 || play_matrix.selected != entry || play_matrix.action != possible)
            fprintf(stderr, "Catalog [%s] option [%s] expected %u received [%s]/%u calls %u..%u\n",
                    input->typed, entry->name, possible, play_matrix.selected ? play_matrix.selected->name : "-",
                    play_matrix.action, selects, play_matrix.selections);
        assert(play_matrix.selections == selects + 1 && play_matrix.selected == entry && play_matrix.action == possible);
        return;
    }
    assert(!strcmp(picker_heading(), entry->name));
    matrix_painted_controls();
    assert_key_text_fits(button("Show results"), "Show results");
    static const struct { unsigned action; const char *title; } choices[] = {
        {VOC_CREATURE, "Creature"}, {VOC_QUANTITY, "Noncreature"},
        {VOC_ABILITY, "Add ability"}, {VOC_COUNTER, "Add counter"},
    };
    for (unsigned i = 0; i < sizeof(choices) / sizeof(*choices); ++i) {
        assert((button(choices[i].title) != NULL) == ((possible & choices[i].action) != 0));
        if (possible & choices[i].action) {
            matrix_click(choices[i].title);
            assert(play_matrix.selections == ++selects && play_matrix.selected == entry &&
                   play_matrix.action == choices[i].action);
        }
    }
    matrix_click("Cancel");
    matrix_click("Show results");
    matrix_heading(input);
    ++play_matrix.reviews;
}

static void matrix_keyboard_pool(keyboard_pool_t pool, const char *name)
{
    memset(&play_matrix, 0, sizeof(play_matrix));
    matrix_add_node((keyboard_t){.pool = pool}, 0, 0);
    for (size_t i = 0; i < play_matrix.count; ++i) {
        keyboard_t input = play_matrix.nodes[i].input;
        matrix_replay(i);
        matrix_heading(&input);
        unsigned cancelled = play_matrix.cancels;
        matrix_click("Cancel");
        assert(play_matrix.cancels == cancelled + 1);
        matches_t matches;
        keyboard_search(&input, &matches);
        if (input.preview) {
            ++play_matrix.previews;
            matrix_painted_controls();
            matrix_option(&input, input.preview);
        } else {
            // Compare each displayed suggestion against an independent, linear
            // catalog walk, including both rows on every "More" page and wrap.
            size_t at = 0, shown = 0;
            do {
                matrix_painted_controls();
                unsigned rows = 0;
                while (at < pool.count && rows < MATCH_PAGE) {
                    const vocabulary_t *entry = &pool.entries[at++];
                    if (!pool.actions_for(entry) || strncasecmp(entry->name, input.typed, strlen(input.typed))) continue;
                    matrix_option(&input, entry);
                    ++shown; ++rows;
                }
                assert(rows && (button("More") != NULL) == (matches.total > MATCH_PAGE));
                if (button("More")) { matrix_click("More"); ++play_matrix.pages; }
            } while (shown < matches.total);
            assert(shown == matches.total && button(matches.page[0]->name));
            // For each legal key, inspect the destination reached by a real
            // touch. Erasing an auto-completion can produce a different parent.
            for (unsigned c = 32; c < 127; ++c) {
                if (!matches.next[c]) continue;
                keyboard_t next = input;
                char key = (char)toupper(c);
                assert(keyboard_type(&next, key));
                matrix_key(key);
                matrix_heading(&next);
                matrix_add_node(next, i, key);
                ++play_matrix.keys;
                keyboard_back(&next);
                matrix_key(0);
                if (!matrix_same(&next, &input)) matrix_replay(i);
            }
            for (unsigned c = 'A'; c <= 'Z'; ++c) {
                char key[2] = {(char)c, 0};
                assert((matrix_keyboard_control(key, true) != NULL) == matches.next[tolower(c)]);
            }
        }
        if (!*input.typed) {
            assert(lv_obj_has_state(button("Erase"), LV_STATE_DISABLED));
            continue;
        }
        keyboard_t erased = input;
        keyboard_back(&erased);
        matrix_key(0);
        matrix_heading(&erased);
        matrix_add_node(erased, i, 0);
        ++play_matrix.back;
    }
    printf("Play matrix %s: %zu prefix/preview states, %u key edges, %u selections, %u More, "
           "%u preview, %u review, %u erase/undo, %u cancel, %u painted controls\n",
           name, play_matrix.count, play_matrix.keys, play_matrix.selections, play_matrix.pages,
           play_matrix.previews, play_matrix.reviews, play_matrix.back, play_matrix.cancels, play_matrix.pixels);
    fflush(stdout);
    free(play_matrix.nodes);
    play_matrix.nodes = NULL;
}

static void matrix_pick_catalog_entry(const char *name)
{
    size_t used = 0;
    while (!matrix_keyboard_control(name, false)) {
        assert(name[used]);
        matrix_key(name[used]);
        const char *heading = picker_heading();
        size_t next = strlen(heading);
        assert(next > used && !strncasecmp(heading, name, next));
        used = next;
    }
    matrix_hit(matrix_keyboard_control(name, false));
}

static void matrix_apply_catalog(void)
{
    // Here the ordinary game owns selection, model mutation and navigation.
    // Each independent trial starts with a clean record. The exhaustive keyboard
    // graph above additionally tests every other page/prefix that can select it.
    for (unsigned mode = 0; mode < 4; ++mode) {
        keyboard_pool_t pool = mode == 0 ? keyboard_names() :
                               mode == 3 ? keyboard_counters() : keyboard_abilities(mode == 2);
        unsigned choices = 0;
        for (size_t i = 0; i < pool.count; ++i) {
            const vocabulary_t *entry = &pool.entries[i];
            unsigned allowed = pool.actions_for(entry);
            for (unsigned action = 1; action <= VOC_COUNTER; action <<= 1) {
                if (!(allowed & action)) continue;
                bool optional = action == VOC_ABILITY && (entry->actions & VOC_ABILITY_OPTIONAL_NUMBER);
                for (unsigned alternate = 0; alternate <= (unsigned)optional; ++alternate) {
                    tracker_ui_reset();
                    if (mode == 2) assert(tracker_confirm_name(&tracker.active, "Rabbit", TRACK_CREATURE));
                    if (mode == 3) {
                        focus(ABILITIES);
                        matrix_click(MTG_SYMBOL_COUNTER);
                    } else matrix_hit(section_edit(mode == 0 ? QUANTITY : ABILITIES));
                    matrix_pick_catalog_entry(entry->name);
                    if (allowed & (allowed - 1)) matrix_click(action == VOC_CREATURE ? "Creature" : "Noncreature");
                    if (action == VOC_ABILITY && (entry->actions & VOC_ABILITY_NUMBER))
                        matrix_click(alternate ? "No number" : "Add");
                    assert(lv_screen_active() == play_screen && tracker_valid(&tracker.active));
                    if (!mode) {
                        assert(tracker.active.mode == (action == VOC_CREATURE ? TRACK_CREATURE : TRACK_NONCREATURE));
                        assert(!strcmp(tracker.active.name, entry->name) && !tracker.active.used);
                        assert(lv_obj_get_child_count(play_screen) == (action == VOC_CREATURE ? 3 : 1));
                        assert(label_on(panel(QUANTITY), entry->name));
                        assert(!!section_edit(QUANTITY) == (action == VOC_CREATURE));
                    } else {
                        uint8_t kind = action == VOC_COUNTER ? MARK_COUNTER :
                            (entry->actions & VOC_ABILITY_NUMBER) && !alternate ? MARK_NUMBERED_ABILITY : MARK_ABILITY;
                        assert(tracker.active.used == 1 && tracker.active.markers[0].amount == 1);
                        assert(tracker_find_marker(&tracker.active, entry->name, kind) == 0);
                        assert(section_expanded(ABILITIES) && !tracker.active.quantity);
                        assert(tracker.active.mode == (mode == 2 ? TRACK_CREATURE : TRACK_UNNAMED));
                    }
                    ++choices;
                }
            }
        }
        printf("Play matrix model dispatch: mode %u, %u applied selections\n", mode, choices);
        fflush(stdout);
    }
    tracker_ui_reset();
}

static void matrix_marker_editor(const char *name, const char *value)
{
    assert(label_on(play_screen, name) && label_on(play_screen, value));
    assert_editor_actions(false, !strcmp(value, "0"));
    assert(!button("Edit number") && !button("Remove ability"));
    assert(!button("+") && !button("-") && !button("Add one") && !button("Remove one"));
    assert(!label_on(play_screen, "Printed ability"));
}

static void matrix_marker_limits(void)
{
    for (unsigned named = 0; named <= 1; ++named) {
        tracker_ui_reset();
        if (named) assert(tracker_confirm_name(&tracker.active, "Rabbit", TRACK_CREATURE));
        assert(tracker_add_marker(&tracker.active, "Flying", MARK_COUNTER));
        tracker.active.markers[0].amount = UINT16_MAX;
        focus(ABILITIES);
        matrix_click(PLAY_COUNTER_PREFIX "Flying ×65535");
        matrix_marker_editor("Flying", "65535");
        assert(label_on(play_screen, "Limit reached"));
        tap(240, 140);
        assert(label_on(play_screen, "65535"));
        tap(240, 290);
        assert(label_on(play_screen, "65534") && tracker.active.markers[0].amount == UINT16_MAX);
        matrix_click("Cancel");
        assert(tracker.active.markers[0].amount == UINT16_MAX);
        matrix_click(MTG_SYMBOL_COUNTER);
        matrix_pick_catalog_entry("Flying");
        assert(label_on(play_screen, "Counter limit reached"));
        assert(tracker.active.used == 1 && tracker.active.markers[0].amount == UINT16_MAX);
        matrix_click("Close");
        matrix_click("Cancel");
        matrix_click(PLAY_COUNTER_PREFIX "Flying ×65535");
        tap(240, 290);
        matrix_click("Save");
        assert(tracker.active.markers[0].amount == UINT16_MAX - 1);
        matrix_click(PLAY_COUNTER_PREFIX "Flying ×65534");
        tap(240, 140);
        assert(label_on(play_screen, "Limit reached"));
        matrix_click("Save");
        assert(tracker.active.markers[0].amount == UINT16_MAX);

        // A full list can still grow an existing ability. A new type needs a slot.
        tracker_ui_reset();
        if (named) assert(tracker_confirm_name(&tracker.active, "Rabbit", TRACK_CREATURE));
        assert(tracker_add_marker(&tracker.active, "Flying", MARK_ABILITY));
        for (unsigned i = 1; i < TRACKER_MARKERS; ++i) {
            char name[20];
            snprintf(name, sizeof(name), "Fixture %u", i);
            assert(tracker_add_marker(&tracker.active, name, MARK_ABILITY));
        }
        focus(ABILITIES);
        matrix_click("Flying");
        matrix_marker_editor("Flying", "1");
        tap(240, 140);
        matrix_click("Save");
        assert(tracker.active.used == TRACKER_MARKERS);
        matrix_click("Flying ×2");
        matrix_marker_editor("Flying", "2");
        tap(240, 290);
        matrix_click("Save");
        matrix_click(MTG_SYMBOL_COUNTER);
        matrix_pick_catalog_entry("Shield");
        assert(label_on(play_screen, "Marker limit reached"));
        matrix_click("Close");
        matrix_click("Cancel");
        // Reach each of the twelve rows, including those beyond the initial viewport.
        for (unsigned row = 0; row < TRACKER_MARKERS; ++row) {
            const char *name = tracker.active.markers[row].name;
            lv_obj_t *entry = button(name);
            assert(entry);
            lv_obj_scroll_to_view(entry, LV_ANIM_OFF);
            matrix_hit(entry);
            matrix_marker_editor(name, "1");
            matrix_click("Back");
            assert(tracker.active.used == TRACKER_MARKERS && section_expanded(ABILITIES));
        }
        matrix_click("Flying");
        tap(240, 290);
        assert(label_on(play_screen, "Remove this entry?") && tracker.active.used == TRACKER_MARKERS);
        matrix_click("Remove");
        assert(tracker.active.used == TRACKER_MARKERS - 1 && !button("Flying"));
        matrix_click(MTG_SYMBOL_COUNTER);
        matrix_pick_catalog_entry("Shield");
        assert(tracker.active.used == TRACKER_MARKERS && tracker_find_marker(&tracker.active, "Shield", MARK_COUNTER) >= 0);

        // The same keyword has two independently editable pills. Conversion
        // is a draft, and committing into an existing type merges the amounts.
        tracker_ui_reset();
        if (named) assert(tracker_confirm_name(&tracker.active, "Rabbit", TRACK_CREATURE));
        assert(tracker_add_marker(&tracker.active, "Flying", MARK_ABILITY));
        assert(tracker_add_marker(&tracker.active, "Flying", MARK_COUNTER));
        focus(ABILITIES);
        assert(button("Flying") && button(PLAY_COUNTER_PREFIX "Flying"));
        matrix_click(PLAY_COUNTER_PREFIX "Flying");
        matrix_marker_editor("Flying", "1");
        assert(label_on(play_screen, "Counter"));
        matrix_click("Make ability");
        assert_editor_actions(true, false);
        assert(label_on(play_screen, "Base ability"));
        matrix_click("Make counter");
        assert_editor_actions(false, false);
        matrix_click("Make ability");
        matrix_click("Cancel");
        assert(button("Flying") && button(PLAY_COUNTER_PREFIX "Flying"));
        matrix_click("Flying");
        matrix_click("Make counter");
        tap(240, 140);
        matrix_click("Save");
        assert(tracker.active.used == 1 && button(PLAY_COUNTER_PREFIX "Flying ×3") && !button("Flying"));
        matrix_click(PLAY_COUNTER_PREFIX "Flying ×3");
        matrix_click("Make ability");
        matrix_click("Save");
        assert(button("Flying ×3") && !counter_available(&tracker.active, "Flying"));
    }
    tracker_ui_reset();
}

static void matrix_play_focus(void)
{
    unsigned transitions = 0, editors = 0;
    for (unsigned mode = 0; mode < 3; ++mode) {
        tracker_ui_reset();
        if (mode) {
            matrix_hit(section_edit(QUANTITY));
            matrix_pick_catalog_entry(mode == 1 ? "Rabbit" : "Treasure");
        }
        unsigned sections = mode == 2 ? 1 : SECTION_COUNT;
        assert(lv_obj_get_child_count(play_screen) == sections);
        for (unsigned source = 0; source < sections; ++source) {
            for (unsigned target = 0; target < sections; ++target) {
                focus(source);
                tracker_record_t previous = tracker.active;
                if (target != source) {
                    lv_point_t point = panel_point(target, 40, 50);
                    assert(lv_indev_search_obj(play_screen, &point) == panel(target));
                    tap(point.x, point.y);
                    assert(section_expanded(target) && !memcmp(&previous, &tracker.active, sizeof(previous)));
                    ++transitions;
                }
                focus(source);
                lv_obj_t *edit = section_edit(target);
                assert((edit != NULL) == (target != QUANTITY || mode == 0 || (mode == 1 && source == QUANTITY)));
                if (!edit) continue;
                matrix_hit(edit);
                const char *leave = target == STATS ? "Back" : "Cancel";
                assert(button(leave));
                assert(label_on(play_screen, target == STATS ? "Base stats" :
                                target == QUANTITY ? "Choose name" : "Add ability"));
                matrix_click(leave);
                assert(section_expanded(target) && !memcmp(&previous, &tracker.active, sizeof(previous)));
                ++editors;
            }
        }
    }
    printf("Play focus matrix: %u directed section changes, %u editor return paths in three modes\n",
           transitions, editors);
    tracker_ui_reset();
}

static void matrix_number_boundaries(void)
{
    const unsigned values[] = {0, 1, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof(values) / sizeof(*values); ++i) {
        tracker_ui_reset();
        assert(tracker_add_numbered_ability(&tracker.active, "Vanishing", values[i]));
        assert(tracker_add_numbered_ability(&tracker.active, "Vanishing", values[i]));
        focus(ABILITIES);
        char title[40], value[12];
        snprintf(title, sizeof(title), "Vanishing %u", values[i]);
        snprintf(value, sizeof(value), "%u", values[i]);
        for (unsigned save = 0; save <= 1; ++save) {
            lv_obj_t *list = lv_obj_get_parent(button(title));
            assert(lv_obj_get_child_count(list) == 2);
            matrix_hit(lv_obj_get_child(list, 1));
            matrix_marker_editor("Vanishing", value);
            assert(!button("No number"));
            if (values[i] == 0 || values[i] == UINT16_MAX) {
                tap(240, values[i] == 0 ? 290 : 140);
                assert(label_on(play_screen, value));
                assert(label_on(play_screen, values[i] == 0 ? "Remove this entry?" : "Limit reached"));
            }
            tap(240, values[i] == UINT16_MAX || values[i] == 1 ? 290 : 140);
            assert(tracker.active.markers[0].amount == values[i] && tracker.active.markers[1].amount == values[i]);
            assert_editor_actions(true, values[i] == 1);
            matrix_click(save ? (values[i] == 1 ? "Remove" : "Save") : "Cancel");
            assert(section_expanded(ABILITIES));
        }
        // Remove affects only the selected numbered instance.
        if (values[i] == 1) {
            assert(tracker.active.used == 1 && tracker.active.markers[0].amount == 1 && button(title));
        } else {
            unsigned updated = values[i] == UINT16_MAX ? values[i] - 1 : values[i] + 1;
            assert(tracker.active.used == 2 && tracker.active.markers[0].amount == values[i]);
            assert(tracker.active.markers[1].amount == updated);
            snprintf(title, sizeof(title), "Vanishing %u", updated);
            assert(button(title));
        }
        if (values[i] == 0) {
            // The unchanged zero on the other copy must still be removable.
            matrix_click("Vanishing 0");
            assert_editor_actions(false, true);
            matrix_click("Remove");
            assert(tracker.active.used == 1 && tracker.active.markers[0].amount == 1);
        }
    }
    tracker_ui_reset();
}

static void matrix_number_touch_gaps(void)
{
    for (unsigned recovery = 0; recovery < 3; ++recovery) {
        matrix_hit(section_edit(ABILITIES));
        matrix_pick_catalog_entry("Absorb");
        tap(240, 290);
        assert(label_on(play_screen, "1") && !button("Remove"));
        finger = (lv_point_t){240, 140};
        touching = true;
        lv_indev_read(touch);
        for (unsigned ms = 0; ms < 580; ms += 20) {
            lv_tick_inc(20);
            lv_indev_read(touch);
        }
        // Feed the same uncertain pointer readings as the board callback.
        // Cross the shared count editor's 600 ms hold deadline without a fresh sample.
        play_gesture_set_sample_confirmed(touch, false);
        for (unsigned ms = 0; ms < 60; ms += 20) {
            lv_tick_inc(20);
            lv_indev_read(touch);
        }
        assert(label_on(play_screen, "1"));
        const char *expected = "1";
        if (recovery == 0) {
            lv_indev_wait_release(touch); // Confirmed outage cancels this press.
        } else if (recovery == 1) {
            expected = "2"; // A real lift before the cutoff completes a normal tap.
        } else {
            play_gesture_set_sample_confirmed(touch, true);
            lv_indev_read(touch);
            assert(label_on(play_screen, "11"));
            // A further half second adds ten more. Lifting must not add a single step.
            lv_tick_inc(500);
            lv_indev_read(touch);
            expected = "21";
        }
        touching = false;
        lv_indev_read(touch);
        assert(label_on(play_screen, expected) && !tracker.active.used);
        play_gesture_set_sample_confirmed(touch, true);
        matrix_click("Cancel");
        matrix_click("Cancel");
    }

    tracker_ui_reset();
    assert(tracker_add_marker(&tracker.active, "Flying", MARK_COUNTER));
    focus(ABILITIES);
    assert(button(PLAY_COUNTER_PREFIX "Flying"));
    lv_point_t row = center(button(PLAY_COUNTER_PREFIX "Flying"));
    finger_down(row.x, row.y);
    finger_move(row.x, row.y + 100);
    finger_up();
    assert(button(PLAY_COUNTER_PREFIX "Flying") && !button("Cancel") && section_expanded(ABILITIES));
    finger_down(row.x, row.y);
    lv_indev_wait_release(touch);
    finger_up();
    assert(button(PLAY_COUNTER_PREFIX "Flying") && !button("Cancel"));
    finger_down(row.x, row.y);
    step(750);
    assert(button(PLAY_COUNTER_PREFIX "Flying") && !button("Cancel"));
    finger_up();
    assert(label_on(play_screen, "1"));
    assert_editor_actions(false, false);
    lv_point_t title = center(label_on(play_screen, "Flying"));
    finger_down(title.x, title.y);
    step(1200);
    finger_up();
    assert(label_on(play_screen, "21"));
    lv_point_t hint = center(label_on(play_screen, "Counter"));
    finger_down(hint.x, hint.y);
    step(700);
    finger_up();
    assert(label_on(play_screen, "11") && tracker.active.markers[0].amount == 1);
    matrix_click("Save");
    assert(tracker.active.markers[0].amount == 11);
    tracker_ui_reset();
}

static void matrix_marker_rebase(void)
{
    tracker_ui_reset();
    assert(tracker_add_marker(&tracker.active, "Shield", MARK_COUNTER));
    focus(ABILITIES);
    matrix_click(PLAY_COUNTER_PREFIX "Shield");
    assert(!button("Make ability"));
    assert_editor_actions(false, false);

    // A credit moves both the displayed amount and the comparison baseline.
    assert(tracker_add_marker(&tracker.active, "Shield", MARK_COUNTER));
    tracker_ui_balance_changed();
    assert(label_on(play_screen, "2"));
    assert_editor_actions(false, false);
    tap(240, 290);
    tap(240, 290);
    assert_editor_actions(true, true);
    assert(tracker_add_marker(&tracker.active, "Shield", MARK_COUNTER));
    tracker_ui_balance_changed();
    assert(label_on(play_screen, "1"));
    assert_editor_actions(true, false);
    tap(240, 140);
    tap(240, 140);
    assert(label_on(play_screen, "3"));
    assert_editor_actions(false, false);
    matrix_click("Back");
    assert(button(PLAY_COUNTER_PREFIX "Shield ×3"));
    tracker_ui_reset();
}

static void matrix_stat_counter_rebase(void)
{
    tracker_ui_reset();
    assert(tracker_set_base_stats(&tracker.active, 1, 1));
    focus(STATS);
    for (unsigned save = 0; save < 2; ++save) {
        matrix_click(MTG_SYMBOL_COUNTER);
        tap(240, 140); // Unsaved local increment.
        assert(tracker_shift_stats(&tracker.active, 1, 1));
        tracker_ui_balance_changed();
        tracker_ui_balance_changed(); // The same credit is applied just once.
        assert(label_on(play_screen, save ? "+3/+3" : "+2/+2"));
        assert_editor_actions(true, false);
        matrix_click(save ? "Save" : "Cancel");
        assert(tracker.active.base_power == 1 && tracker.active.base_toughness == 1);
        assert_stats(save ? 4 : 2, save ? 4 : 2);
    }
    tracker_ui_reset();
}

static void test_play_matrix(void)
{
    // Simulate storage becoming unavailable during an open edit.
    press_edit(STATS);
    tap(240, 140);
    device_transfers()->uncertain = true;
    matrix_click("Save");
    assert(label_on(play_screen, "Storage uncertain. Restart to check."));
    assert_footer_button("Close");
    matrix_click("Close");
    device_transfers()->uncertain = false;
    assert(!tracker.active.base_power && !tracker.active.base_toughness);
    matrix_play_focus();
    matrix_marker_limits();
    matrix_number_boundaries();
    matrix_marker_rebase();
    matrix_stat_counter_rebase();
    matrix_number_touch_gaps();
    matrix_apply_catalog();
    lv_obj_t *catalog = mtg_screen_create();
    lv_screen_load(catalog);
    matrix_keyboard_pool(keyboard_names(), "names");
    matrix_keyboard_pool(keyboard_counters(), "counters");
    matrix_keyboard_pool(keyboard_abilities(false), "paper abilities");
    matrix_keyboard_pool(keyboard_abilities(true), "creature abilities");
    lv_screen_load(play_screen);
    lv_obj_delete(catalog);
}
