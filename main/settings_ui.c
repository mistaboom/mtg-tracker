#include "settings_ui.h"
#include "device_settings.h"
#include "device_power.h"
#include "power_page.h"
#include "device_update.h"
#include "device_wifi.h"
#include "font_catalog.h"
#include "fonts/font_faces.h"
#include "password_ui.h"
#include "quick_history.h"
#include "theme_catalog.h"
#include "ui_theme.h"
#include "update_page.h"
#include <string.h>
#include <stdio.h>
#include <inttypes.h>

typedef enum {
    SETTINGS, BRIGHTNESS, FONTS, THEMES, MAGIC, HARMONIES, FAMILY_LIST, PREVIEW, GROUPS, DISCOVERY,
    REQUEST, JOIN_CODE, WIFI, NETWORKS, NETWORK_NAME, HIDDEN_PASSWORD, PASSWORD, OPEN_NETWORK, POWER, UPDATES,
    STORAGE, CONFIRM_STORAGE
} settings_page_t;

typedef enum {
    CLEAR_HISTORY, RESET_PREFERENCES, CLEAR_NETWORKS, FORGET_GROUP, FACTORY_RESET
} storage_action_t;

static struct {
    lv_obj_t *screen, *list, *leave, *save;
    settings_ui_callbacks_t hooks;
    settings_page_t page, network_return, power_return;
    mtg_theme_id_t saved_theme;
    uint8_t saved_brightness, live_brightness;
    uint8_t saved_font, draft_font, rendered_font;
    mtg_theme_family_t family;
    unsigned index;
    mtg_label_box_t percent, eco, detail, update;
    int home_scroll, network_scroll, storage_scroll;
    storage_action_t storage_action;
    settings_page_t storage_return;
    char running[UPDATE_RUNNING_SIZE];
    const char *notice;
    lv_point_t press_origin;
    uint32_t generation, wifi_generation, pair_generation;
    wifi_network_t selected;
    uint64_t displayed[GROUP_NEARBY];
    bool radio_ok, storage_ok, wireless, external_power, from_power;
    device_power_phase_t power_phase;
    // One editor is active at a time. Its deliberate selection stays pinned
    // across peer updates, even when the peer briefly matches the draft.
    device_settings_draft_t draft;
} ui;

enum {
    WIDTH = MTG_COUNT_WIDTH,
    STATUS_H = 2 * MTG_SPACE_SM,
    PREVIEW_SWIPE_DISTANCE = 56,
};

static void show_page(settings_page_t page);
static lv_obj_t *scrolling_list(int top);

static intptr_t choice(lv_event_t *event)
{
    return (intptr_t)lv_event_get_user_data(event);
}

static void draw_power(void) { show_page(POWER); }
static void return_settings(void) { show_page(SETTINGS); }

static void leave_power(void)
{
    show_page(ui.power_return);
    if (ui.external_power) ui.hooks.close(NULL);
}

static void enter_power(bool external, bool delivery)
{
    ui.external_power = external;
    ui.power_return = external ? SETTINGS : ui.page;
    power_page_enter(draw_power, leave_power, return_settings, delivery);
    show_page(POWER);
}

static void open_power(lv_event_t *event)
{
    (void)event;
    enter_power(false, false);
}

void settings_ui_open_power(void) { enter_power(true, false); }
void settings_ui_open_delivery(void) { enter_power(true, true); }

static void go(lv_event_t *event)
{
    settings_page_t page = (settings_page_t)choice(event);
    if (page == POWER) { open_power(event); return; }
    if (page == WIFI && !device_wireless_enabled()) return;
    if (page == UPDATES) update_page_enter();
    show_page(page);
}

static void show_notice(const char *text)
{
    ui.notice = text;
    mtg_label_box_set_text(&ui.detail, text);
}

static void footer(const char *text, lv_event_cb_t cb, intptr_t value)
{
    // A second tap on Save must not close the page that opened Power.
    lv_obj_t *button = mtg_footer_action(ui.screen, text, MTG_SLOT_FULL, MTG_ACTION_PLAIN, NULL, 0);
    if (ui.from_power) mtg_separate_taps(button);
    lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, (void *)value);
}

static void action_pair(const char *primary, lv_event_cb_t cancel, lv_event_cb_t confirm)
{
    // Reserve space while the preview palette is active, before a Save can fail.
    ui.detail = mtg_page_caption(ui.screen, mtg_action_y(ui.screen, 0) - MTG_ROW_GAP - STATUS_H,
                                 STATUS_H, MTG_HEADING, "");
    ui.leave = mtg_footer_action(ui.screen, "Cancel", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, cancel, 0);
    ui.save = mtg_footer_action(ui.screen, primary, MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, confirm, 0);
}

static void update_edit_actions(void)
{
    mtg_edit_actions_update(ui.leave, ui.save, device_draft_dirty(&ui.draft));
}

static void edit_actions(lv_event_cb_t cancel, lv_event_cb_t save)
{
    action_pair("Save", cancel, save);
    update_edit_actions();
}

static void refresh_progress(const update_snapshot_t *v)
{
    char progress[40];
    const char *text = "";
    if (v->state == UPDATE_DEFERRED) text = "Update on next power-on";
    else if (v->state == UPDATE_READY) text = "Firmware ready";
    else if (v->state == UPDATE_DOWNLOADING) {
        snprintf(progress, sizeof(progress), "Firmware update %d%%", v->progress);
        text = v->verifying ? "Verifying firmware" : progress;
    } else if (v->state == UPDATE_FAILED || v->failed_trial)
        text = "Update failed. Open Update.";
    if (!strcmp(text, lv_label_get_text(ui.update.label))) return;
    mtg_label_box_set_text(&ui.update, text);
}

static void update_back(lv_event_t *event)
{
    (void)event;
    show_page(SETTINGS);
}

static void update_play(lv_event_t *event)
{
    (void)event;
    show_page(SETTINGS);
    ui.hooks.play();
}

static void update_swipe(lv_event_t *event)
{
    if (ui.page != UPDATES) return;
    lv_indev_t *pointer = lv_event_get_indev(event);
    if (pointer) lv_indev_wait_release(pointer);
    show_page(SETTINGS);
}

static const char *wifi_summary(void)
{
    if (!device_wifi_enabled()) return "Off";
    switch (device_wifi_status()->state) {
    case NET_CONNECTING: return "Connecting...";
    case NET_ASSOCIATED: return "Connected, waiting for IP";
    case NET_ONLINE: return "Connected";
    case NET_BAD_PASSWORD: return "Check password";
    case NET_NOT_FOUND: return "Network unavailable";
    case NET_ERROR: return "Connection failed";
    default: return "Offline";
    }
}

static mtg_label_box_t menu_notice(void)
{
    return mtg_page_caption(ui.screen, MTG_LIST_TOP - MTG_NOTE_HEIGHT, MTG_NOTE_HEIGHT, MTG_HINT, "");
}

static void home(void)
{
    char percent[8];
    snprintf(percent, sizeof(percent), "%u%%", (unsigned)ui.saved_brightness);
    mtg_page_heading(ui.screen, "Settings");
    // Progress gets a fixed line so updates never move the title or tap targets.
    ui.update = menu_notice();
    update_snapshot_t v = device_update_snapshot();
    snprintf(ui.running, sizeof(ui.running), "%s", v.running);
    char version[sizeof(v.running) + 8];
    snprintf(version, sizeof(version), "Version %s", *v.running ? v.running : "unavailable");
    refresh_progress(&v);
    // Compact rows leave the start of the fifth item visible as a scroll cue.
    lv_obj_t *list = scrolling_list(MTG_LIST_TOP);
    mtg_fade_scroll_edges(list);
    const tracker_group_t *g = device_group();
    const char *group = device_pair_status()->state == PAIR_REQUEST ? "Join request" :
                        g->saved.id ? g->saved.name : g->saved.joining ? "Joining..." : "Standalone";
    char power[48];
    snprintf(power, sizeof power, "Radio %s   Motion %s", ui.wireless ? "on" : "off",
             device_settings_get().motion ? "on" : "off");
    ui.power_phase = device_power_status().phase;
    bool pending = ui.power_phase != POWER_IDLE && ui.power_phase != POWER_COMPLETE;
    const struct { const char *name, *value; settings_page_t page; } rows[] = {
        {"Brightness", percent, BRIGHTNESS},
        {"Theme", mtg_theme_name(ui.saved_theme), THEMES},
        {"Font", mtg_font_name(ui.saved_font), FONTS},
        {"Groups", group, GROUPS},
        {"Wi-Fi", ui.wireless ? wifi_summary() : "Battery saver", WIFI},
        {"Power", pending ? "Review wireless shutdown" : power, POWER},
        {"Update", version, UPDATES},
        {"Storage", "History, settings and reset", STORAGE},
    };
    for (unsigned i = 0; i < sizeof(rows) / sizeof(*rows); ++i) {
        bool disabled = rows[i].page == WIFI && !ui.wireless;
        lv_obj_t *row = mtg_value_row(list, rows[i].name, rows[i].value, 0, i * MTG_ROW_STEP, WIDTH, MTG_ACTION_HEIGHT,
                                      false, disabled ? NULL : go, rows[i].page);
        if (disabled) mtg_button_disable(row);
    }
    if (ui.home_scroll) lv_obj_scroll_to_y(list, ui.home_scroll, LV_ANIM_OFF);
    footer("Done", ui.hooks.close, 0);
}

static void update_percent(void)
{
    char text[8];
    snprintf(text, sizeof(text), "%u%%", (unsigned)ui.live_brightness);
    mtg_label_box_set_text(&ui.percent, text);
    mtg_label_box_set_text(&ui.eco, ui.live_brightness <= DEVICE_ECO_MAX ? "In Eco range" : "Above Eco range");
}

static void slide(lv_event_t *event)
{
    lv_obj_t *slider = lv_event_get_current_target(event);
    uint8_t value = (uint8_t)lv_slider_get_value(slider);
    if (value == ui.live_brightness) return;
    if (!ui.hooks.set_brightness(value)) {
        lv_slider_set_value(slider, ui.live_brightness, LV_ANIM_OFF);
        show_notice("Could not set brightness");
        return;
    }
    device_draft_set(&ui.draft, PREF_BRIGHTNESS, value);
    ui.live_brightness = value;
    if (ui.notice) {
        ui.notice = NULL;
        mtg_label_box_set_text(&ui.detail, "");
    }
    update_percent();
    update_edit_actions();
}

static void cancel_brightness(lv_event_t *event)
{
    (void)event;
    uint8_t saved = device_settings_get().brightness;
    if (ui.draft.count && ui.live_brightness != saved && !ui.hooks.set_brightness(saved)) {
        show_notice("Could not restore brightness");
        return;
    }
    show_page(SETTINGS);
}

static void save_brightness(lv_event_t *event)
{
    (void)event;
    if (!device_draft_dirty(&ui.draft)) return;
    if (!ui.hooks.save_brightness(ui.live_brightness)) {
        show_notice(device_group()->saved.joining ? "Waiting for group settings" : "Could not save brightness");
        return;
    }
    show_page(SETTINGS);
}

static void brightness(void)
{
    mtg_page_heading(ui.screen, "Brightness");
    int track_y = MTG_SCREEN_SIZE / 2;
    int eco_y = track_y - MTG_SPACE_MD - MTG_NOTE_HEIGHT;
    ui.percent = mtg_role_box(ui.screen, "", MTG_PAGE_INSET, MTG_LIST_TOP, WIDTH, eco_y - MTG_LIST_TOP,
                              MTG_FEATURE_NUMBER, true);
    ui.eco = mtg_page_caption(ui.screen, eco_y, MTG_NOTE_HEIGHT, MTG_NOTE, "");
    update_percent();
    lv_obj_t *slider = lv_slider_create(ui.screen);
    mtg_style_brightness_slider(slider);
    int inset = MTG_PAGE_INSET + MTG_SPACE_SM;
    int width = MTG_SCREEN_SIZE - 2 * inset;
    lv_obj_set_width(slider, width);
    lv_obj_set_pos(slider, inset, track_y);
    lv_slider_set_range(slider, DEVICE_BRIGHTNESS_MIN, DEVICE_BRIGHTNESS_MAX);
    lv_slider_set_value(slider, ui.live_brightness, LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, slide, LV_EVENT_VALUE_CHANGED, NULL);
    // The bracket and its label sit below the full slider hit area.
    int end = inset + width * (DEVICE_ECO_MAX - DEVICE_BRIGHTNESS_MIN) /
                       (DEVICE_BRIGHTNESS_MAX - DEVICE_BRIGHTNESS_MIN);
    int y = track_y + MTG_SPACE_LG;
    lv_obj_set_pos(mtg_divider_create(ui.screen, end - inset), inset, y);
    for (int side = 0; side < 2; ++side) {
        lv_obj_t *tick = mtg_divider_create(ui.screen, MTG_LINE_WIDTH);
        lv_obj_set_height(tick, MTG_SPACE_XS + MTG_LINE_WIDTH);
        lv_obj_set_pos(tick, side ? end - MTG_LINE_WIDTH : inset, y - MTG_SPACE_XS);
    }
    char guide[24];
    snprintf(guide, sizeof guide, "Eco %u-%u%%", DEVICE_BRIGHTNESS_MIN, DEVICE_ECO_MAX);
    // Center the guide on its bracket, with room for wider typefaces even
    // when the page inset grows and shortens the slider.
    mtg_role_box(ui.screen, guide, 0, y + MTG_SPACE_XS, end + inset, MTG_NOTE_HEIGHT, MTG_NOTE, false);
    edit_actions(cancel_brightness, save_brightness);
}

static void choose_font(lv_event_t *event)
{
    device_draft_set(&ui.draft, PREF_FONT, (uint8_t)choice(event));
    show_page(FONTS);
}

static void cancel_font(lv_event_t *event)
{
    (void)event;
    show_page(SETTINGS);
}

static void save_font(lv_event_t *event)
{
    (void)event;
    if (!device_draft_dirty(&ui.draft)) return;
    if (!device_settings_save_font(ui.draft_font)) {
        show_notice("Could not save font");
        return;
    }
    show_page(SETTINGS);
}

static void fonts(void)
{
    mtg_page_heading(ui.screen, "Source typefaces");
    edit_actions(cancel_font, save_font);
    ui.list = mtg_menu_list(ui.screen, MTG_PAGE_TITLE_BOTTOM, ui.detail.top);
    for (uint8_t id = 0; id < MTG_FONT_COUNT; ++id) {
        lv_obj_t *row = mtg_font_row(ui.list, id, WIDTH, id * MTG_MENU_STEP, id == ui.draft_font);
        lv_obj_add_event_cb(row, choose_font, LV_EVENT_CLICKED, (void *)(uintptr_t)id);
    }
    mtg_action_list_fit(ui.list, MTG_FONT_COUNT * MTG_MENU_STEP - MTG_ROW_GAP);
}

static settings_page_t family_parent(void)
{
    switch (mtg_theme_family_group(ui.family)) {
    case MTG_GROUP_MAGIC: return MAGIC;
    case MTG_GROUP_HARMONIES: return HARMONIES;
    default: return THEMES;
    }
}

static mtg_theme_id_t candidate(void)
{
    return mtg_theme_family_at(ui.family, ui.index);
}

static settings_page_t locate_theme(mtg_theme_id_t saved)
{
    unsigned count = mtg_theme_family_size(ui.family);
    for (ui.index = 0; ui.index < count; ++ui.index)
        if (candidate() == saved) return PREVIEW;
    ui.index = 0;
    return FAMILY_LIST;
}

static void choose_family(lv_event_t *event)
{
    ui.family = (mtg_theme_family_t)choice(event);
    show_page(locate_theme(device_settings_get().theme_id));
}

static lv_obj_t *scrolling_list(int top)
{
    ui.list = mtg_menu_list(ui.screen, top, mtg_action_y(ui.screen, 0) - MTG_SPACE_SM);
    return ui.list;
}

static lv_obj_t *discovery_list(const char *status)
{
    // Failed selections replace the hint, never a tappable result.
    ui.detail = mtg_page_caption(ui.screen, MTG_PAGE_TITLE_BOTTOM, MTG_CAPTION_HEIGHT, MTG_CAPTION, status);
    return scrolling_list(MTG_PAGE_TITLE_BOTTOM + MTG_CAPTION_HEIGHT + MTG_ROW_GAP);
}

static void categories(settings_page_t page)
{
    static const struct { const char *title; mtg_theme_group_t group; } menus[] = {
        [THEMES] = {"Theme", MTG_GROUP_TOP},
        [MAGIC] = {"Magic", MTG_GROUP_MAGIC},
        [HARMONIES] = {"Color harmonies", MTG_GROUP_HARMONIES},
    };
    mtg_page_heading(ui.screen, menus[page].title);
    lv_obj_t *list = scrolling_list(MTG_LIST_TOP);
    unsigned row = 0;
    for (unsigned family = 0; family < MTG_FAMILY_COUNT; ++family) {
        if (mtg_theme_family_group(family) == menus[page].group && mtg_theme_family_size(family))
            mtg_menu_action(list, mtg_theme_family_name(family), row++, choose_family, family);
    }
    if (page == THEMES) {
        mtg_menu_action(list, menus[MAGIC].title, row++, go, MAGIC);
        mtg_menu_action(list, menus[HARMONIES].title, row, go, HARMONIES);
    }
    footer("Back", go, page == THEMES ? SETTINGS : THEMES);
}

static void select_preview(unsigned index)
{
    ui.index = index;
    device_draft_set(&ui.draft, PREF_THEME, candidate());
    show_page(PREVIEW);
}

static void choose_preview(lv_event_t *event)
{
    select_preview((unsigned)choice(event));
}

static void family_list(void)
{
    mtg_page_heading(ui.screen, mtg_theme_family_name(ui.family));
    lv_obj_t *list = scrolling_list(MTG_LIST_TOP);
    lv_obj_t *selected = NULL;
    unsigned count = mtg_theme_family_size(ui.family);
    for (unsigned i = 0; i < count; ++i) {
        mtg_theme_id_t id = mtg_theme_family_at(ui.family, i);
        lv_obj_t *row = mtg_value_row(list, mtg_theme_name(id), mtg_theme_detail(id), 0, i * MTG_MENU_STEP,
                                  WIDTH, MTG_MENU_ROW_HEIGHT, id == ui.saved_theme,
                                  choose_preview, i);
        if (i == ui.index) selected = row;
    }
    if (selected) lv_obj_scroll_to_view(selected, LV_ANIM_OFF);
    footer("Back", go, family_parent());
}

static void move_preview(int delta)
{
    int count = (int)mtg_theme_family_size(ui.family);
    select_preview((unsigned)(((int)ui.index + delta + count) % count));
}

static void step_preview(lv_event_t *event)
{
    move_preview((int)choice(event));
}

static void preview_touch(lv_event_t *event)
{
    if (ui.page != PREVIEW) return;
    lv_indev_t *pointer = lv_event_get_indev(event);
    if (!pointer || lv_indev_get_type(pointer) != LV_INDEV_TYPE_POINTER) return;
    lv_point_t point;
    lv_indev_get_point(pointer, &point);
    if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
        ui.press_origin = point;
        return;
    }
    // Use total displacement so a slow drag across Save also browses.
    int dx = point.x - ui.press_origin.x, dy = point.y - ui.press_origin.y;
    if (LV_MAX(LV_ABS(dx), LV_ABS(dy)) < PREVIEW_SWIPE_DISTANCE) return;
    lv_indev_reset(pointer, lv_event_get_target(event));
    if (LV_ABS(dx) > LV_ABS(dy)) move_preview(dx < 0 ? 1 : -1);
}

static void take_theme(lv_event_t *event)
{
    (void)event;
    if (!device_draft_dirty(&ui.draft)) return;
    if (!ui.hooks.save_theme(candidate())) {
        show_notice(device_group()->saved.joining ? "Waiting for group settings" : "Could not save theme");
        return;
    }
    show_page(SETTINGS);
}

static void cancel_preview(lv_event_t *event)
{
    (void)event;
    show_page(FAMILY_LIST);
}

static void preview(void)
{
    mtg_theme_id_t id = candidate();
    mtg_page_heading(ui.screen, mtg_theme_name(id));
    int y = MTG_SCREEN_SIZE / 2;
    mtg_role_box(ui.screen, mtg_theme_detail(id), MTG_PAGE_INSET, MTG_LIST_TOP, WIDTH, y - MTG_LIST_TOP,
                 MTG_CAPTION, true);
    int arrow_w = MTG_MENU_ROW_HEIGHT;
    int mid_y = y + MTG_MENU_ROW_HEIGHT / 2;
    int start = MTG_PAGE_INSET + arrow_w + MTG_SPACE_SM;
    int line_width = MTG_SCREEN_SIZE / 2 - MTG_SPACE_LG - start;
    for (int side = 0; side < 2; ++side) {
        int x = side ? MTG_SCREEN_SIZE - MTG_PAGE_INSET - arrow_w : MTG_PAGE_INSET;
        lv_obj_t *arrow = mtg_action(ui.screen, side ? ">" : "<", x, y, arrow_w, MTG_MENU_ROW_HEIGHT,
                                     MTG_ACTION_PLAIN, step_preview, side ? 1 : -1);
        mtg_style_step_symbol(arrow);
        lv_obj_t *line = mtg_divider_create(ui.screen, line_width);
        lv_obj_set_pos(line, side ? MTG_SCREEN_SIZE - start - line_width : start, mid_y);
    }
    char position[12];
    snprintf(position, sizeof(position), "%u/%u", ui.index + 1, mtg_theme_family_size(ui.family));
    mtg_role_box(ui.screen, position, MTG_SCREEN_SIZE / 2 - MTG_SPACE_LG, y,
                 2 * MTG_SPACE_LG, MTG_MENU_ROW_HEIGHT, MTG_CAPTION, false);
    edit_actions(cancel_preview, take_theme);
    // Let a swipe starting on disabled Save reach the screen. LVGL otherwise
    // absorbs the contact without sending the preview its gesture events.
    if (lv_obj_has_state(ui.save, LV_STATE_DISABLED)) lv_obj_set_clickable(ui.save, false);
    // A swipe rebuilds the preview and deletes its buttons. Handle the event
    // on its original target so LVGL can finish dispatching it safely.
    for (unsigned i = 0; i < lv_obj_get_child_count(ui.screen); ++i) {
        lv_obj_t *child = lv_obj_get_child(ui.screen, i);
        if (lv_obj_check_type(child, &lv_button_class)) {
            lv_obj_add_event_cb(child, preview_touch, LV_EVENT_PRESSED, NULL);
            lv_obj_add_event_cb(child, preview_touch, LV_EVENT_RELEASED, NULL);
        }
    }
}

static const struct {
    const char *name, *summary, *description, *confirm, *done;
} storage_actions[] = {
    [CLEAR_HISTORY] = {"Clear quick actions history", "Keep active trackers",
        "Clear saved shortcuts on this\ntracker and its group?\nActive trackers stay available.",
        "Clear", "History cleared"},
    [RESET_PREFERENCES] = {"Reset preferences", "Appearance and power",
        "Restore appearance and power\ndefaults? Changes also apply\nto your group.",
        "Reset", "Preferences reset"},
    [CLEAR_NETWORKS] = {"Clear Wi-Fi networks", "Remove saved networks here",
        "Remove saved networks from\nthis tracker? Your group can\nstill share new networks.",
        "Clear", "Networks cleared"},
    [FORGET_GROUP] = {"Forget group", "Leave this group",
        "Leave this group and remove\nits shared Wi-Fi credentials?\nYour own network stays saved.",
        "Forget", "Group forgotten"},
    [FACTORY_RESET] = {"Factory reset", "Erase this tracker and restart",
        "Erase this tracker's game, history,\nsettings, group and Wi-Fi,\nthen restart? Firmware stays.\nThis cannot be undone.",
        "Erase", "Restarting"}
};

static void ask_storage(storage_action_t action)
{
    ui.storage_action = action;
    ui.storage_return = ui.page;
    show_page(CONFIRM_STORAGE);
}

static void select_storage(lv_event_t *event)
{
    ask_storage((storage_action_t)choice(event));
}

static void storage(void)
{
    mtg_page_heading(ui.screen, "Storage");
    ui.detail = menu_notice();
    lv_obj_t *list = scrolling_list(MTG_LIST_TOP);
    mtg_fade_scroll_edges(list);
    const group_saved_t *saved = &device_group()->saved;
    for (unsigned i = 0; i < sizeof(storage_actions) / sizeof(*storage_actions); ++i) {
        bool disabled = i == FORGET_GROUP && !saved->id && !saved->joining;
        lv_obj_t *row = mtg_value_row(list, storage_actions[i].name,
            disabled ? "Standalone" : storage_actions[i].summary, 0, i * MTG_ROW_STEP, WIDTH,
            MTG_ACTION_HEIGHT, false, disabled ? NULL : select_storage, i);
        if (disabled) mtg_button_disable(row);
    }
    if (ui.storage_scroll) lv_obj_scroll_to_y(list, ui.storage_scroll, LV_ANIM_OFF);
    footer("Back", go, SETTINGS);
}

static void cancel_storage(lv_event_t *event)
{
    (void)event;
    show_page(ui.storage_return);
}

static void apply_storage(lv_event_t *event)
{
    (void)event;
    const char *error = NULL;
    switch (ui.storage_action) {
    case CLEAR_HISTORY:
        if (!quick_history_clear()) error = "Could not clear history";
        break;
    case RESET_PREFERENCES:
        if (!device_settings_reset_preferences()) error = "Could not reset preferences";
        break;
    case CLEAR_NETWORKS:
        if (!device_wifi_forget_networks()) error = device_group()->saved.joining
            ? "Finish joining first" : "Could not clear networks";
        break;
    case FORGET_GROUP:
        if (!device_group_forget()) error = "Could not forget group";
        break;
    case FACTORY_RESET:
        error = device_factory_reset();
        break;
    }
    if (error) {
        show_notice(error);
        return;
    }
    show_page(ui.storage_return);
    if (ui.page == STORAGE) show_notice(storage_actions[ui.storage_action].done);
}

static void confirm_storage(void)
{
    mtg_page_heading(ui.screen, ui.storage_return == GROUPS ? "Groups" : "Storage");
    const char *description = storage_actions[ui.storage_action].description;
    if (!device_group()->saved.id && !device_group()->saved.joining) {
        if (ui.storage_action == CLEAR_HISTORY)
            description = "Clear saved shortcuts?\nYour current tracker stays.";
        if (ui.storage_action == RESET_PREFERENCES)
            description = "Restore the default appearance\nand power settings?";
        if (ui.storage_action == CLEAR_NETWORKS)
            description = "Remove saved networks\nfrom this tracker?";
    }
    mtg_status_message(ui.screen, storage_actions[ui.storage_action].name, description);
    // Bind confirmation after the repeat guard so a rapid second tap on a
    // menu row cannot approve the destructive action it just uncovered.
    action_pair(storage_actions[ui.storage_action].confirm, cancel_storage, NULL);
    mtg_separate_taps(ui.save);
    lv_obj_add_event_cb(ui.save, apply_storage, LV_EVENT_CLICKED, NULL);
}

static void group_action(lv_event_t *event)
{
    if (!device_wireless_enabled()) { show_page(GROUPS); return; }
    switch (choice(event)) {
    case 0:
        if (!device_group_create()) { show_notice("Could not create group"); return; }
        break;
    case 1:
        if (device_group()->saved.id) {
            const pair_status_t *pair = device_pair_status();
            if (pair->state == PAIR_REQUEST && pair->generation == ui.pair_generation) show_page(REQUEST);
            return;
        }
        device_group_discover(true);
        show_page(DISCOVERY);
        return;
    case 2:
        ask_storage(FORGET_GROUP);
        return;
    }
    show_page(GROUPS);
}

// Groups and Wi-Fi have a status area above three action rows. Keep Back
// pinned and let the body scroll if the chosen spacing needs more room.
static int status_actions(int min_status_height)
{
    int bottom = mtg_action_y(ui.screen, 0) - MTG_ROW_GAP;
    int height = bottom - MTG_PAGE_TITLE_BOTTOM;
    ui.list = mtg_action_list(ui.screen, 0, MTG_PAGE_TITLE_BOTTOM, lv_obj_get_content_width(ui.screen), height);
    int actions = 3 * MTG_ROW_STEP - MTG_ROW_GAP;
    int top = LV_MAX(height - actions, min_status_height);
    mtg_action_list_fit(ui.list, top + actions);
    return top;
}

static void groups(void)
{
    const tracker_group_t *g = device_group();
    bool member = g->saved.id || g->saved.joining;
    mtg_page_heading(ui.screen, "Groups");
    char status[80], detail[80];
    if (member) {
        snprintf(status, sizeof(status), "%s %s", g->saved.id ? "Member of" : "Joining", g->saved.name);
        snprintf(detail, sizeof(detail), "%016" PRIX64 "   %u nearby", g->saved.id ? g->saved.id :
                 g->saved.joining, group_peer_count(g));
    } else {
        snprintf(status, sizeof(status), "Standalone");
        snprintf(detail, sizeof(detail), "Create a group or join a nearby table");
    }
    if (!ui.wireless) {
        ui.detail = mtg_page_caption(ui.screen, MTG_LIST_TOP, MTG_NOTE_HEIGHT, MTG_HINT, status);
        mtg_status_message(ui.screen, "Wireless is off.", member ?
            "Your group is saved.\nTurn wireless on in Power\nto resume automatically." :
            "Turn wireless on in Power\nto create or join a group.");
        mtg_footer_action(ui.screen, "Back", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, go, SETTINGS);
        mtg_footer_action(ui.screen, "Open Power", MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, open_power, 0);
        return;
    }
    const pair_status_t *pair = device_pair_status();
    const char *hint = NULL;
    switch (pair->state) {
    case PAIR_REQUEST: hint = "New tracker nearby. Tap Join to review"; break;
    case PAIR_COMPARE:
        snprintf(detail, sizeof(detail), "On a trusted tracker, open Groups > Join\nFor tracker %012" PRIX64, g->device);
        hint = pair->code;
        break;
    case PAIR_DENIED: hint = "Join denied. Forget to try again"; break;
    case PAIR_FAILED: hint = "Join failed. Forget to try again"; break;
    case PAIR_LEGACY: hint = "To share Wi-Fi, Forget then Create or Join"; break;
    case PAIR_WAIT: hint = "Checking Join code..."; break;
    default: break;
    }
    if (!device_group_storage_ok() || g->storage_error)
        snprintf(detail, sizeof(detail), "Storage unavailable");
    else if (!device_group_radio_ok()) snprintf(detail, sizeof(detail), "Radio unavailable. Retrying...");
    static const char *const actions[] = {"Create", "Join", "Forget"};
    int y = status_actions(STATUS_H + MTG_STATUS_HEIGHT + MTG_CAPTION_HEIGHT);
    mtg_page_caption(ui.list, 0, STATUS_H, MTG_VALUE, status);
    int detail_y = STATUS_H;
    int hint_y = y - MTG_CAPTION_HEIGHT;
    ui.detail = mtg_page_caption(ui.list, detail_y, hint_y - detail_y, MTG_CAPTION, detail);
    if (hint) {
        bool code = pair->state == PAIR_COMPARE;
        mtg_page_caption(ui.list, hint_y, MTG_CAPTION_HEIGHT, code ? MTG_FEATURE_NUMBER : MTG_CAPTION, hint);
    }
    // Keep actions stationary when a request or pairing code appears.
    for (unsigned i = 0; i < 3; ++i) {
        lv_obj_t *button = mtg_row_action(ui.list, actions[i], y, MTG_SLOT_FULL,
                                          MTG_ACTION_PLAIN, group_action, i);
        bool available = i == 2 ? member : !member || (i == 1 && pair->state == PAIR_REQUEST);
        if (!available) mtg_button_disable(button);
        y += MTG_ROW_STEP;
    }
    footer("Back", go, SETTINGS);
}

static void join_selected(lv_event_t *event)
{
    unsigned slot = choice(event);
    // Bind to the identity rendered, even when a beacon expired during a press.
    if (slot < GROUP_NEARBY && device_group_join(ui.displayed[slot])) show_page(GROUPS);
    else show_notice("Group unavailable. Try again");
}

static void discovery(void)
{
    const tracker_group_t *g = device_group();
    mtg_page_heading(ui.screen, "Nearby groups");
    lv_obj_t *list = discovery_list("Choose a group");
    unsigned row = 0;
    for (unsigned i = 0; i < GROUP_NEARBY; ++i) {
        ui.displayed[i] = g->nearby[i].id;
        if (!ui.displayed[i]) continue;
        char code[17];
        snprintf(code, sizeof(code), "%016" PRIX64, ui.displayed[i]);
        mtg_value_row(list, g->nearby[i].name, code, 0, row++ * MTG_MENU_STEP, WIDTH,
                      MTG_MENU_ROW_HEIGHT, false, join_selected, i);
    }
    if (!row) {
        const char *detail = !device_group_storage_ok() ? "Storage unavailable" :
                             !device_group_radio_ok() ? "Radio unavailable. Retrying..." :
                             "Searching for groups...";
        mtg_label_box_set_text(&ui.detail, detail);
    }
    footer("Back", go, GROUPS);
}

static void deny(lv_event_t *event)
{
    (void)event;
    bool ok = device_pair_decide(ui.pair_generation, NULL);
    show_page(GROUPS);
    if (!ok) show_notice("Request changed. Review again");
}

static void request(void)
{
    mtg_page_heading(ui.screen, "Join request");
    char peer[48];
    snprintf(peer, sizeof(peer), "Tracker %012" PRIX64, device_pair_status()->peer);
    int y = MTG_LIST_TOP;
    mtg_page_caption(ui.screen, y, MTG_STATUS_HEIGHT, MTG_VALUE, peer);
    y += MTG_STATUS_HEIGHT;
    mtg_page_caption(ui.screen, y, mtg_action_y(ui.screen, 1) - MTG_ROW_GAP - y, MTG_CAPTION,
                     "Only approve a tracker\nyou trust. It gets group\nWi-Fi passwords and can\napprove other trackers.");
    y = mtg_action_y(ui.screen, 1);
    mtg_row_action(ui.screen, "Deny", y, MTG_SLOT_LEFT, MTG_ACTION_PLAIN, deny, 0);
    mtg_row_action(ui.screen, "Enter code", y, MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, go, JOIN_CODE);
    footer("Back", go, GROUPS);
}

static const char *approve(const char *digits)
{
    if (!device_pair_decide(ui.pair_generation, digits)) return "Request changed. Cancel and review";
    show_page(GROUPS);
    return NULL;
}

static void cancel_private(lv_event_t *event)
{
    (void)event;
    if (ui.page == HIDDEN_PASSWORD) show_page(NETWORK_NAME);
    else show_page(ui.page == JOIN_CODE ? REQUEST : ui.network_return);
}

// The font covers printable ASCII. Keep the original bytes for connection,
// and label every row with its channel and AP suffix to distinguish names.
static void display_ssid(char out[33], const wifi_network_t *ap)
{
    unsigned i = 0;
    for (; i < 32 && ap->ssid[i]; ++i) {
        unsigned char c = ap->ssid[i];
        out[i] = c >= ' ' && c <= '~' ? (char)c : '?';
    }
    out[i] = 0;
}

static const char *connect_network(const char *password)
{
    if (!device_wifi_connect(&ui.selected, password)) return "Could not save network";
    show_page(WIFI);
    return NULL;
}

static void hidden_network(lv_event_t *event)
{
    (void)event;
    if (device_group()->saved.joining) return;
    ui.network_return = ui.page;
    ui.selected = (wifi_network_t){0};
    show_page(NETWORK_NAME);
}

static const char *enter_password(const char *name)
{
    // Returning to the name keeps the SSID, clears any password and leaves
    // the saved network unchanged.
    // The shared profile stores the entire fixed-width field. Drop any tail
    // left by editing a longer name before sending it to trusted members.
    ui.selected = (wifi_network_t){.hidden = true};
    snprintf(ui.selected.ssid, sizeof(ui.selected.ssid), "%.32s", name);
    show_page(HIDDEN_PASSWORD);
    return NULL;
}

static void connect_open(lv_event_t *event)
{
    (void)event;
    const char *error = connect_network("");
    if (error) show_notice(error);
}

static void enter_network(void)
{
    char ssid[33];
    display_ssid(ssid, &ui.selected);
    if (ui.page == PASSWORD || ui.page == HIDDEN_PASSWORD) {
        password_ui_draw(ui.screen, ENTRY_PASSWORD, ssid,
                         ui.page == HIDDEN_PASSWORD, connect_network, cancel_private);
        return;
    }
    mtg_page_heading(ui.screen, "Open network");
    mtg_status_message(ui.screen, ssid, "No password or\nWi-Fi encryption");
    action_pair("Connect", cancel_private, connect_open);
}

static void select_network(lv_event_t *event)
{
    const wifi_status_t *status = device_wifi_status();
    unsigned index = choice(event);
    if (status->generation != ui.wifi_generation || index >= status->count) return;
    ui.selected = status->aps[index];
    ui.network_return = NETWORKS;
    ui.network_scroll = lv_obj_get_scroll_y(lv_obj_get_parent(lv_event_get_current_target(event)));
    show_page(ui.selected.open ? OPEN_NETWORK : PASSWORD);
}

static void scan(lv_event_t *event)
{
    (void)event;
    if (!device_wifi_scan()) { show_notice("Scan unavailable. Try again"); return; }
    ui.network_scroll = 0;
    show_page(NETWORKS);
}

static void empty_scan(const wifi_status_t *s)
{
    const bool filtered = s->unsupported_count || s->outside_count;
    const char *summary = s->scan_error ? "Scan failed. Try again" :
                          filtered ? "No networks to list" :
                          s->unnamed_count ? "Only hidden networks found" : "No networks detected";
    ui.detail = mtg_page_caption(ui.screen, MTG_PAGE_TITLE_BOTTOM, MTG_CAPTION_HEIGHT, MTG_VALUE, summary);
    const int top = MTG_PAGE_TITLE_BOTTOM + MTG_CAPTION_HEIGHT;
    const int button_y = mtg_action_y(ui.screen, 1);
    const int hint_h = 2 * STATUS_H;
    const int hint_y = button_y - MTG_ROW_GAP - hint_h;
    if (!s->scan_error && filtered) {
        // These are scan records, so two radios with the same name can
        // contribute twice. Show each reason present, without naming an AP.
        const struct { const char *label; unsigned count; } reasons[] = {
            {"Unsupported security", s->unsupported_count},
            {"Unsupported channel", s->outside_count},
            {"Hidden names", s->unnamed_count},
        };
        int height = MTG_CAPTION_HEIGHT;
        int rows = !!s->unsupported_count + !!s->outside_count + !!s->unnamed_count;
        int y = top + (hint_y - top - rows * height) / 2;
        for (unsigned i = 0; i < sizeof(reasons) / sizeof(reasons[0]); ++i) {
            if (!reasons[i].count) continue;
            char text[48];
            snprintf(text, sizeof(text), "%s (%u)", reasons[i].label, reasons[i].count);
            mtg_page_caption(ui.screen, y, height, MTG_CAPTION, text);
            y += height;
        }
    } else if (!s->scan_error) {
        const char *hint = s->unnamed_count ? "Match capitals and spaces" : "Move closer and scan again";
        mtg_page_caption(ui.screen, top, hint_y - top, MTG_CAPTION, hint);
    }
    mtg_page_caption(ui.screen, hint_y, hint_h, MTG_CAPTION,
                     "For hidden WPA2 Personal,\nenter the exact name.");
    mtg_row_action(ui.screen, "Hidden network", button_y, MTG_SLOT_FULL, MTG_ACTION_PRIMARY, hidden_network, 0);
}

static void networks(void)
{
    const wifi_status_t *s = device_wifi_status();
    mtg_page_heading(ui.screen, "2.4 GHz networks");
    if (!s->scanning && (s->scan_error || !s->count)) {
        empty_scan(s);
    } else {
        lv_obj_t *list = discovery_list(s->scanning ? "Searching..." : "Choose a network");
        for (unsigned i = 0; !s->scanning && i < s->count; ++i) {
            const wifi_network_t *ap = &s->aps[i];
            char ssid[33], detail[48];
            display_ssid(ssid, ap);
            snprintf(detail, sizeof(detail), "Channel %u   %02X%02X%02X   %s", ap->channel,
                     ap->bssid[3], ap->bssid[4], ap->bssid[5], ap->open ? "Open" : "Password");
            mtg_value_row(list, ssid, detail, 0, i * MTG_MENU_STEP, WIDTH, MTG_MENU_ROW_HEIGHT, false, select_network, i);
        }
        if (ui.network_scroll) lv_obj_scroll_to_y(list, ui.network_scroll, LV_ANIM_OFF);
    }
    mtg_footer_action(ui.screen, "Back", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, go, WIFI);
    lv_obj_t *again = mtg_footer_action(ui.screen, "Scan again", MTG_SLOT_RIGHT,
                                       MTG_ACTION_PRIMARY, scan, 0);
    if (s->scanning) mtg_button_disable(again);
}

static void edit_password(lv_event_t *event)
{
    (void)event;
    const wifi_network_t *saved = device_wifi_saved();
    if (!saved || saved->open || device_wifi_status()->generation != ui.wifi_generation ||
        device_group()->generation != ui.generation) return;
    ui.selected = *saved;
    ui.network_return = WIFI;
    show_page(PASSWORD);
}

static void set_wifi(lv_event_t *event)
{
    if (choice(event) ? device_wifi_resume() : device_wifi_off()) show_page(WIFI);
    else show_notice("Could not save Wi-Fi setting");
}

static void wifi(void)
{
    const wifi_status_t *s = device_wifi_status();
    const wifi_network_t *saved = device_wifi_saved();
    bool enabled = device_wifi_enabled();
    mtg_page_heading(ui.screen, "Wi-Fi");
    char ssid[33] = "No network selected", status[64];
    if (saved) display_ssid(ssid, saved);
    int line_h = MTG_NOTE_HEIGHT;
    int actions = status_actions(2 * STATUS_H + 2 * line_h + MTG_ROW_GAP);
    int y = 0;
    mtg_page_caption(ui.list, y, STATUS_H, MTG_VALUE, ssid);
    if (enabled && s->state == NET_ONLINE)
        snprintf(status, sizeof(status), "IP %s   Channel %u", s->ip, s->channel);
    else snprintf(status, sizeof(status), "%s", wifi_summary());
    y += STATUS_H;
    ui.detail = mtg_page_caption(ui.list, y, STATUS_H, MTG_CAPTION, status);
    y += STATUS_H;
    uint64_t mac = device_group()->device;
    char station[32];
    snprintf(station, sizeof(station), "MAC %02X:%02X:%02X:%02X:%02X:%02X",
             (unsigned)(mac >> 40) & 255, (unsigned)(mac >> 32) & 255, (unsigned)(mac >> 24) & 255,
             (unsigned)(mac >> 16) & 255, (unsigned)(mac >> 8) & 255, (unsigned)mac & 255);
    mtg_page_caption(ui.list, y, line_h, MTG_HINT, mac ? station : "Station unavailable");
    y += line_h;
    bool joining = device_group()->saved.joining != 0;
    mtg_page_caption(ui.list, y, line_h, MTG_HINT, joining ? "Finish Join before choosing a network" :
                     "Disconnect keeps nearby groups available");
    y = actions;
    lv_obj_t *find = mtg_row_action(ui.list, "Find network", y, MTG_SLOT_FULL, MTG_ACTION_PLAIN, scan, 0);
    y += MTG_ROW_STEP;
    lv_obj_t *hidden = mtg_row_action(ui.list, "Hidden network", y, MTG_SLOT_FULL,
                                      MTG_ACTION_PLAIN, hidden_network, 0);
    if (joining) {
        mtg_button_disable(find);
        mtg_button_disable(hidden);
    }
    y += MTG_ROW_STEP;
    bool editable = saved && !saved->open;
    if (editable)
        mtg_row_action(ui.list, "Change password", y, MTG_SLOT_LEFT, MTG_ACTION_PLAIN, edit_password, 0);
    mtg_row_action(ui.list, enabled ? "Disconnect" : "Resume Wi-Fi", y,
                   editable ? MTG_SLOT_RIGHT : MTG_SLOT_FULL, MTG_ACTION_PLAIN, set_wifi, !enabled);
    footer("Back", go, SETTINGS);
}

static void show_page(settings_page_t page)
{
    const pair_status_t *pair = device_pair_status();
    if (!device_wireless_enabled()) {
        if (page >= WIFI && page <= OPEN_NETWORK) page = SETTINGS;
        if (page >= GROUPS && page <= JOIN_CODE) page = GROUPS;
    }
    if ((page == REQUEST || page == JOIN_CODE) &&
        (pair->state != PAIR_REQUEST || pair->generation != ui.pair_generation)) page = GROUPS;
    if (ui.page != page && (ui.page == PASSWORD || ui.page == JOIN_CODE ||
                            ui.page == NETWORK_NAME || ui.page == HIDDEN_PASSWORD)) password_ui_clear();
    if (page == WIFI || page == NETWORKS) ui.selected = (wifi_network_t){0};
    if (ui.page == UPDATES && page != UPDATES) update_page_leave();
    if (ui.page == DISCOVERY && page != DISCOVERY) device_group_discover(false);
    // Preserve the menu position on a redraw, including a Power toggle or
    // a font selection if the current row dimensions require scrolling.
    int scroll = ui.list ? lv_obj_get_scroll_y(ui.list) : 0;
    if (ui.page == SETTINGS) ui.home_scroll = scroll;
    if (ui.page == STORAGE) ui.storage_scroll = scroll;
    // A receive can land while Save is held and the redraw is deferred.
    // Read the committed state on navigation too. Only an actual selection
    // pins a draft. Automatically opening the current theme is not an edit.
    device_settings_t saved = device_settings_get();
    if (page != BRIGHTNESS && page != FONTS && page != PREVIEW) ui.draft.count = 0;
    ui.live_brightness = device_draft_value(&ui.draft, PREF_BRIGHTNESS);
    ui.draft_font = device_draft_value(&ui.draft, PREF_FONT);
    if (page == PREVIEW && !ui.draft.count && candidate() != saved.theme_id)
        page = locate_theme(saved.theme_id);
    ui.saved_theme = saved.theme_id;
    ui.saved_brightness = saved.brightness;
    ui.saved_font = saved.font_id;
    ui.rendered_font = mtg_font_current();
    ui.generation = device_group()->generation;
    ui.wifi_generation = device_wifi_status()->generation;
    ui.pair_generation = pair->generation;
    ui.radio_ok = device_group_radio_ok();
    ui.storage_ok = device_group_storage_ok();
    ui.wireless = device_wireless_enabled();
    // Built-in LVGL widgets copy the preview colors into their local styles.
    // Drawing an off-screen game page still uses the saved theme.
    mtg_theme_preview(page == PREVIEW ? candidate() : page == POWER ? power_page_theme() : ui.saved_theme);
    if (ui.page != page || page == SETTINGS) scroll = 0;
    ui.list = NULL;
    lv_obj_clean(ui.screen);
    mtg_style_screen(ui.screen);
    if (ui.page != page) ui.from_power = ui.page == POWER;
    ui.page = page;
    ui.notice = NULL;
    switch (page) {
    case SETTINGS: home(); break;
    case STORAGE: storage(); break;
    case CONFIRM_STORAGE: confirm_storage(); break;
    case POWER: ui.list = power_page_draw(ui.screen); break;
    case UPDATES: update_page_draw(ui.screen, update_back, update_play, open_power); break;
    case GROUPS: groups(); break;
    case DISCOVERY: discovery(); break;
    case REQUEST: request(); break;
    case JOIN_CODE:
        password_ui_draw(ui.screen, ENTRY_JOIN_CODE, "Enter the new tracker's code", false, approve, cancel_private);
        break;
    case WIFI: wifi(); break;
    case NETWORKS: networks(); break;
    case NETWORK_NAME:
        password_ui_draw(ui.screen, ENTRY_NETWORK_NAME, ui.selected.ssid, false, enter_password, cancel_private);
        break;
    case HIDDEN_PASSWORD:
    case PASSWORD:
    case OPEN_NETWORK: enter_network(); break;
    case BRIGHTNESS: brightness(); break;
    case FONTS: fonts(); break;
    case THEMES:
    case MAGIC:
    case HARMONIES: categories(page); break;
    case FAMILY_LIST: family_list(); break;
    case PREVIEW: preview(); break;
    }
    if (scroll && ui.list) lv_obj_scroll_to_y(ui.list, scroll, LV_ANIM_OFF);
    // A second pointer report can reach these controls before the next frame.
    lv_obj_update_layout(ui.screen);
    mtg_theme_preview(MTG_THEME_INVALID);
}

lv_obj_t *settings_ui_create(const settings_ui_callbacks_t *callbacks)
{
    password_ui_clear();
    ui.page = SETTINGS;
    ui.from_power = false;
    ui.list = NULL;
    ui.home_scroll = 0;
    ui.storage_scroll = 0;
    ui.screen = mtg_screen_create();
    ui.hooks = *callbacks;
    lv_obj_set_press_lock(ui.screen, true);
    lv_obj_add_event_cb(ui.screen, update_swipe, LV_EVENT_GESTURE_RIGHT, NULL);
    lv_obj_add_event_cb(ui.screen, preview_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(ui.screen, preview_touch, LV_EVENT_RELEASED, NULL);
    show_page(SETTINGS);
    return ui.screen;
}

bool settings_ui_brightness_preview(void)
{
    return (ui.page == BRIGHTNESS && ui.draft.count) ||
           (ui.page == POWER && power_page_brightness_preview());
}

void settings_ui_refresh(void)
{
    if (!ui.screen) return;
    if (ui.page == POWER && power_page_finish_enable()) return;
    bool version_change = false;
    if (ui.page == SETTINGS) {
        update_snapshot_t v = device_update_snapshot();
        refresh_progress(&v);
        version_change = strcmp(ui.running, v.running) != 0;
    } else if (ui.page == UPDATES) update_page_refresh();
    const tracker_group_t *g = device_group();
    device_settings_t saved = device_settings_get();
    bool prefs = version_change || (ui.draft.count && ui.storage_ok != device_group_storage_ok()) ||
                 (ui.page == SETTINGS && ui.power_phase != device_power_status().phase) ||
                 ui.wireless != device_wireless_enabled() ||
                 (ui.page == POWER && power_page_changed()) || saved.theme_id != ui.saved_theme || saved.brightness != ui.saved_brightness ||
                 saved.font_id != ui.saved_font || ui.rendered_font != mtg_font_current();
    bool status = ui.generation != g->generation || ui.radio_ok != device_group_radio_ok() ||
                  ui.storage_ok != device_group_storage_ok();
    bool wifi_change = ui.wifi_generation != device_wifi_status()->generation;
    bool pair_change = ui.pair_generation != device_pair_status()->generation;
    if (!prefs && !status && !wifi_change && !pair_change) return;
    // Never discard a pressed control underneath the finger.
    if (mtg_input_pressed()) return;
    bool redraw = prefs || (status && (ui.page == SETTINGS || ui.page == STORAGE || ui.page == POWER || ui.page == GROUPS || ui.page == DISCOVERY || ui.page == WIFI)) ||
                  (wifi_change && (ui.page == SETTINGS || ui.page == WIFI || ui.page == NETWORKS)) ||
                  (pair_change && (ui.page == SETTINGS || ui.page == GROUPS || ui.page == REQUEST ||
                                   ui.page == JOIN_CODE || ui.page == WIFI));
    if (redraw) {
        settings_page_t before = ui.page;
        const char *notice = ui.wireless == device_wireless_enabled() ? ui.notice : NULL;
        show_page(ui.page);
        // A reloaded membership can change both the saved theme and the
        // pairing generation. Keep an editor's own Save error visible.
        bool stale = (ui.draft.count && !device_draft_dirty(&ui.draft)) ||
                     (ui.page == DISCOVERY && !g->storage_error) ||
                     (ui.page == GROUPS && pair_change) ||
                     ((ui.page == WIFI || ui.page == NETWORKS) && wifi_change);
        if (notice && !stale && before == ui.page) show_notice(notice);
    } else {
        ui.generation = g->generation;
        ui.wifi_generation = device_wifi_status()->generation;
        ui.pair_generation = device_pair_status()->generation;
        ui.radio_ok = device_group_radio_ok();
        ui.storage_ok = device_group_storage_ok();
    }
}
