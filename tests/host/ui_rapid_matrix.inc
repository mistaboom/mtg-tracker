/* Record targets from laid-out screens, then replay identical consecutive
 * pointer reports without forcing a layout or a display refresh between taps. */
typedef struct {
    const char *button;
    int panel_index, x, y;
} rapid_action_t;

static const rapid_action_t rapid_actions[] = {
    {.panel_index = ABILITIES + 1}, {.button = "Absorb"}, {.x = 240, .y = 140},
    {.button = "Add"}, {.button = "Absorb 2"}, {.x = 240, .y = 290}, {.button = "Cancel"},
    {.button = "Absorb 2"}, {.x = 240, .y = 290}, {.button = "Save"},
    {.button = "Absorb 1"}, {.x = 240, .y = 290}, {.button = "Remove"},
    {.panel_index = ABILITIES + 1}, {.button = "F"}, {.button = "L"}, {.button = "Y"},
    {.button = "Flying"}, {.button = "Flying"}, {.x = 240, .y = 290}, {.button = "Remove"},
    {.panel_index = QUANTITY + 1}, {.button = "More"}, {.button = "G"},
    {.button = "Erase"}, {.button = "Cancel"},
    {.panel_index = STATS + 1}, {.x = 140, .y = 140}, {.button = "Save"},
    {.panel_index = STATS + 1}, {.x = 340, .y = 140}, {.button = "Cancel"},
    {.panel_index = ABILITIES + 1}, {.button = "Absorb"}, {.button = "Cancel"},
    {.button = "Cancel"}, {.panel_index = QUANTITY + 1}, {.button = "Cancel"},
};

static uint32_t rapid_view_digest(lv_obj_t *obj, uint32_t hash)
{
    uint32_t n = lv_obj_get_child_count(obj);
    hash = (hash ^ n) * UINT32_C(16777619);
    if (lv_obj_check_type(obj, &lv_label_class)) {
        const unsigned char *p = (const unsigned char *)lv_label_get_text(obj);
        while (*p) hash = (hash ^ *p++) * UINT32_C(16777619);
    }
    for (uint32_t i = 0; i < n; ++i)
        hash = rapid_view_digest(lv_obj_get_child(obj, i), hash);
    return hash;
}

static void rapid_tap(lv_point_t point)
{
    finger = point;
    touching = true;
    lv_indev_read(touch);
    touching = false;
    lv_indev_read(touch);
}

static void drag_on_release(lv_point_t from, lv_point_t to)
{
    // The lift is the first report carrying the endpoint on a busy display.
    finger = from;
    touching = true;
    lv_indev_read(touch);
    finger = to;
    touching = false;
    lv_indev_read(touch);
}

static void drag_between_buttons(const char *start, const char *finish)
{
    drag_on_release(center(button(start)), center(button(finish)));
}

static void test_crossed_buttons(void)
{
    reboot();
    press_edit(QUANTITY);
    drag_between_buttons("G", "H");
    assert(!strcmp(picker_heading(), "Choose name"));
    lv_point_t g = center(button("G")), h = center(button("H"));
    swipe(g.x, g.y, h.x, h.y);
    assert(!strcmp(picker_heading(), "Choose name"));
    press("G");
    assert(!strcmp(picker_heading(), "G"));
    drag_between_buttons("Erase", "Cancel");
    assert(!strcmp(picker_heading(), "G"));
    press("Cancel");

    press_edit(ABILITIES);
    press("Absorb");
    assert(!button("+") && !button("-"));
    drag_on_release((lv_point_t){240, 140}, (lv_point_t){240, 290});
    assert(label_on(play_screen, "1"));
    drag_between_buttons("Add", "Cancel");
    assert(button("Add") && !tracker.active.used);
    press("Add");
    assert(button("Absorb 1") && tracker.active.used == 1);
    press("Absorb 1");
    tap(240, 290);
    assert(label_on(play_screen, "Remove this entry?"));
    drag_between_buttons("Remove", "Cancel");
    assert(button("Remove") && tracker.active.used == 1);
    press("Cancel");

    press_side(1150);
    drag_between_buttons("Brightness", "Theme");
    assert(button("Done"));
    press("Brightness");
    assert(button("Save"));
    press("Back");
    press("Done");
    assert(lv_screen_active() == play_screen && tracker.active.used == 1);
}

static bool same_rapid_record(const tracker_record_t *a, const tracker_record_t *b)
{
    if (a->quantity != b->quantity || a->mode != b->mode || a->used != b->used ||
        a->base_power != b->base_power || a->base_toughness != b->base_toughness ||
        a->power_modifier != b->power_modifier || a->toughness_modifier != b->toughness_modifier ||
        strcmp(a->name, b->name)) return false;
    for (unsigned i = 0; i < a->used; ++i)
        if (a->markers[i].amount != b->markers[i].amount || a->markers[i].kind != b->markers[i].kind ||
            strcmp(a->markers[i].name, b->markers[i].name)) return false;
    return true;
}

static void test_rapid_matrix(bool print_trace)
{
    enum { count = sizeof(rapid_actions) / sizeof(rapid_actions[0]) };
    lv_point_t points[count];
    uint32_t views[count];
    tracker_record_t records[count];
    for (int pass = 0; pass < 2; ++pass) {
        reboot();
        for (unsigned i = 0; i < count; ++i) {
            const rapid_action_t *action = &rapid_actions[i];
            if (pass == 0) {
                lv_obj_t *target = action->panel_index ? section_edit(action->panel_index - 1) :
                                   action->button ? button(action->button) : NULL;
                if (action->panel_index || action->button) {
                    if (!target) fprintf(stderr, "Missing reference button at rapid step %u (%s)\n", i,
                                         action->button ? action->button : "pencil");
                    assert(target);
                    points[i] = center(target);
                } else points[i] = (lv_point_t){action->x, action->y};
            }
            rapid_tap(points[i]);
            assert(tracker_valid(&tracker.active) && lv_screen_active() == play_screen);
            uint32_t digest = rapid_view_digest(play_screen, UINT32_C(2166136261));
            if (pass == 0) {
                views[i] = digest;
                records[i] = tracker.active;
                if (print_trace) printf("TOUR %u %d %d %08x\n", i, (int)points[i].x, (int)points[i].y, (unsigned)digest);
            } else {
                if (digest != views[i] || !same_rapid_record(&records[i], &tracker.active)) {
                    fprintf(stderr, "Rapid tap %u (%s) at %d,%d left a different view or record\n",
                            i, action->button ? action->button : "surface", (int)points[i].x, (int)points[i].y);
                    assert(false);
                }
            }
        }
        assert(!tracker.active.used && tracker.active.base_power == 1 && tracker.active.base_toughness == 1);
    }
    printf("Verified %u successive Play/editor presses with and without a layout between reports.\n", count);
    test_crossed_buttons();
}
