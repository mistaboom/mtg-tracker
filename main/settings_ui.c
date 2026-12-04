#include "settings_ui.h"
#include "device_settings.h"
#include "device_update.h"
#include "device_wifi.h"
#include "password_ui.h"
#include "theme_catalog.h"
#include "ui_theme.h"
#include <stdio.h>
#include <inttypes.h>

typedef enum {
    SETTINGS, BRIGHTNESS, THEMES, MAGIC, HARMONIES, FAMILY_LIST, PREVIEW, GROUPS, DISCOVERY,
    REQUEST, JOIN_CODE, WIFI, NETWORKS, NETWORK_NAME, HIDDEN_PASSWORD, PASSWORD, OPEN_NETWORK
} settings_page_t;

static struct {
    lv_obj_t *screen, *error_label;
    settings_ui_callbacks_t hooks;
    settings_page_t page;
    mtg_theme_id_t saved_theme;
    uint8_t saved_brightness, live_brightness;
    mtg_theme_family_t family;
    unsigned index;
    mtg_label_box_t percent, detail, update;
    int progress;
    bool deferred;
    const char *notice;
    lv_point_t press_origin;
    uint32_t generation, wifi_generation, pair_generation;
    wifi_network_t selected;
    uint64_t displayed[GROUP_NEARBY];
    bool radio_ok, storage_ok, brightness_draft;
} ui;

enum {
    LEFT = MTG_SPACE_LG,
    WIDTH = MTG_SCREEN_SIZE - 2 * LEFT,
    LIST_TOP = MTG_SPACE_MD * 4,
    FOOTER_H = MTG_MIN_TOUCH + MTG_SPACE_SM,
    ROW_H = MTG_MIN_TOUCH + MTG_SPACE_XS,
    ROW_STEP = ROW_H + MTG_SPACE_XS,
    RIGHT_HALF = MTG_SCREEN_SIZE / 2 + MTG_SPACE_XS,
};

static void show_page(settings_page_t page);

static int footer_y(void)
{
    return mtg_footer_y(lv_obj_get_content_height(ui.screen), FOOTER_H);
}

static intptr_t choice(lv_event_t *event)
{
    return (intptr_t)lv_event_get_user_data(event);
}

static void go(lv_event_t *event)
{
    show_page((settings_page_t)choice(event));
}

static mtg_label_box_t text_box(lv_obj_t *parent, const char *text, int x, int y, int w,
                                int h, mtg_text_role_t role, unsigned max_px)
{
    mtg_label_box_t box = mtg_label_box(parent, x, y, w, h, max_px);
    mtg_label_box_style(&box, role, true);
    box.max_px = max_px;
    mtg_label_box_set_text(&box, text);
    return box;
}

static void heading(const char *text)
{
    text_box(ui.screen, text, LEFT, MTG_SPACE_SM, WIDTH, ROW_H, MTG_SECTION_TITLE, 40);
}

static void show_error(const char *text)
{
    ui.notice = text;
    if (ui.page == GROUPS || ui.page == WIFI || ui.page == NETWORKS) {
        mtg_label_box_set_text(&ui.detail, text);
        return;
    }
    if (!ui.error_label) {
        ui.error_label = mtg_caption(ui.screen, "", MTG_FONT_BODY, LEFT,
                                     footer_y() - MTG_SPACE_LG, WIDTH);
    }
    lv_label_set_text(ui.error_label, text);
}

static void footer(const char *text, lv_event_cb_t cb, intptr_t value)
{
    mtg_action(ui.screen, text, LEFT, footer_y(), WIDTH, FOOTER_H, MTG_ACTION_ACCENT_TEXT, cb, value);
}

static void action_pair(const char *primary, lv_event_cb_t cancel, lv_event_cb_t confirm)
{
    int y = footer_y();
    lv_obj_t *left = mtg_action(ui.screen, "Cancel", LEFT, y, MTG_PAIR_WIDTH, FOOTER_H,
                                MTG_ACTION_PLAIN, cancel, 0);
    lv_obj_t *right = mtg_action(ui.screen, primary, RIGHT_HALF, y, MTG_PAIR_WIDTH, FOOTER_H,
                                 MTG_ACTION_PRIMARY, confirm, 0);
    mtg_guard_action_pair(left, right);
}

// Reuse the same two-line control for a setting/value and a preset/color list.
static lv_obj_t *value_row(lv_obj_t *parent, const char *name, const char *detail, int x, int y,
                           int width, int height, bool selected, lv_event_cb_t cb, intptr_t arg)
{
    lv_obj_t *row = mtg_button_create(parent, width, height, selected);
    lv_obj_set_pos(row, x, y);
    int label_width = width - 2 * MTG_SPACE_SM;
    int name_h = height * 3 / 5;
    bool tall = height > ROW_H;
    mtg_label_box_t name_box = text_box(row, name, MTG_SPACE_SM, 2, label_width,
                                         name_h - 2, MTG_HEADING, tall ? 32 : 24);
    // The small second line sits on a raised surface, so give it the brighter title ink.
    mtg_label_box_t detail_box = text_box(row, detail, MTG_SPACE_SM, name_h, label_width,
                                          height - name_h - 2, MTG_SECTION_TITLE, tall ? 24 : 16);
    if (selected) {
        mtg_style_on_accent(name_box.label);
        mtg_style_on_accent(detail_box.label);
    }
    lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, (void *)arg);
    return row;
}

static void refresh_progress(void)
{
    int progress = device_update_progress();
    bool deferred = progress == 100 && !device_update_ready() && !device_update_block_input();
    if (ui.progress == progress && ui.deferred == deferred) return;
    ui.progress = progress;
    ui.deferred = deferred;
    char text[40] = "";
    if (deferred) snprintf(text, sizeof(text), "Update on next power-on");
    else if (progress >= 0) snprintf(text, sizeof(text), "Firmware update %d%%", progress);
    mtg_label_box_set_text(&ui.update, text);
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

static void home(void)
{
    char percent[8];
    snprintf(percent, sizeof(percent), "%u%%", (unsigned)ui.saved_brightness);
    heading("Settings");
    int y = LIST_TOP + MTG_SPACE_SM;
    int top = MTG_SPACE_SM + ROW_H;
    ui.update = text_box(ui.screen, "", LEFT, top, WIDTH, y - top, MTG_CAPTION, 24);
    ui.progress = -1;
    refresh_progress();
    int row_height = (footer_y() - MTG_SPACE_SM - y - 3 * MTG_SPACE_XS) / 4;
    int step = row_height + MTG_SPACE_XS;
    value_row(ui.screen, "Brightness", percent, LEFT, y, WIDTH, row_height,
              false, go, BRIGHTNESS);
    value_row(ui.screen, "Theme", mtg_theme_name(ui.saved_theme), LEFT, y + step,
              WIDTH, row_height, false, go, THEMES);
    const tracker_group_t *g = device_group();
    value_row(ui.screen, "Groups", device_pair_status()->state == PAIR_REQUEST ? "Join request" :
              g->saved.id ? g->saved.name :
              g->saved.joining ? "Joining..." : "Standalone", LEFT, y + 2 * step,
              WIDTH, row_height, false, go, GROUPS);
    value_row(ui.screen, "Wi-Fi", wifi_summary(), LEFT, y + 3 * step, WIDTH, row_height, false, go, WIFI);
    footer("Done", ui.hooks.close, 0);
}

static void update_percent(void)
{
    char text[8];
    snprintf(text, sizeof(text), "%u%%", (unsigned)ui.live_brightness);
    mtg_label_box_set_text(&ui.percent, text);
}

static void slide(lv_event_t *event)
{
    lv_obj_t *slider = lv_event_get_current_target(event);
    uint8_t value = (uint8_t)lv_slider_get_value(slider);
    if (value == ui.live_brightness) return;
    if (!ui.hooks.set_brightness(value)) {
        lv_slider_set_value(slider, ui.live_brightness, LV_ANIM_OFF);
        show_error("Could not set brightness");
        return;
    }
    ui.brightness_draft = true;
    ui.live_brightness = value;
    ui.notice = NULL;
    if (ui.error_label) lv_label_set_text(ui.error_label, "");
    update_percent();
}

static void cancel_brightness(lv_event_t *event)
{
    (void)event;
    ui.saved_brightness = device_settings_get().brightness;
    if (ui.live_brightness != ui.saved_brightness &&
        !ui.hooks.set_brightness(ui.saved_brightness)) {
        show_error("Could not restore brightness");
        return;
    }
    ui.live_brightness = ui.saved_brightness;
    show_page(SETTINGS);
}

static void save_brightness(lv_event_t *event)
{
    (void)event;
    if (!ui.hooks.save_brightness(ui.live_brightness)) {
        show_error(device_group()->saved.joining ? "Waiting for group settings" : "Could not save brightness");
        return;
    }
    ui.saved_brightness = ui.live_brightness;
    show_page(SETTINGS);
}

static void brightness(void)
{
    heading("Brightness");
    ui.percent = text_box(ui.screen, "", LEFT, LIST_TOP, WIDTH, MTG_PRIMARY_TOUCH_HEIGHT,
                          MTG_SECTION_NUMBER, 64);
    update_percent();
    lv_obj_t *slider = lv_slider_create(ui.screen);
    mtg_style_brightness_slider(slider);
    int inset = LEFT + MTG_SPACE_SM;
    lv_obj_set_size(slider, MTG_SCREEN_SIZE - 2 * inset, MTG_SPACE_SM);
    lv_obj_set_pos(slider, inset, MTG_SCREEN_SIZE / 2);
    lv_obj_set_ext_click_area(slider, (MTG_MIN_TOUCH - MTG_SPACE_SM) / 2);
    lv_slider_set_range(slider, DEVICE_BRIGHTNESS_MIN, DEVICE_BRIGHTNESS_MAX);
    lv_slider_set_value(slider, ui.live_brightness, LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, slide, LV_EVENT_VALUE_CHANGED, NULL);
    action_pair("Save", cancel_brightness, save_brightness);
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

static void choose_family(lv_event_t *event)
{
    ui.family = (mtg_theme_family_t)choice(event);
    unsigned count = mtg_theme_family_size(ui.family);
    for (ui.index = 0; ui.index < count; ++ui.index) {
        if (candidate() == ui.saved_theme) {
            show_page(PREVIEW);
            return;
        }
    }
    ui.index = 0;
    show_page(FAMILY_LIST);
}

static lv_obj_t *scrolling_list(int top)
{
    lv_obj_t *list = lv_obj_create(ui.screen);
    lv_obj_remove_style_all(list);
    lv_obj_set_pos(list, LEFT, top);
    lv_obj_set_size(list, WIDTH, footer_y() - MTG_SPACE_SM - top);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    mtg_style_scrollbar(list);
    return list;
}

static void menu_button(lv_obj_t *list, const char *name, unsigned row, lv_event_cb_t cb, intptr_t value)
{
    mtg_action(list, name, 0, row * ROW_STEP, WIDTH, ROW_H, MTG_ACTION_PLAIN, cb, value);
}

static void categories(settings_page_t page)
{
    static const struct { const char *title; mtg_theme_group_t group; } menus[] = {
        [THEMES] = {"Theme", MTG_GROUP_TOP},
        [MAGIC] = {"Magic", MTG_GROUP_MAGIC},
        [HARMONIES] = {"Color harmonies", MTG_GROUP_HARMONIES},
    };
    heading(menus[page].title);
    lv_obj_t *list = scrolling_list(LIST_TOP + MTG_SPACE_SM);
    unsigned row = 0;
    for (unsigned family = 0; family < MTG_FAMILY_COUNT; ++family) {
        if (mtg_theme_family_group(family) == menus[page].group && mtg_theme_family_size(family))
            menu_button(list, mtg_theme_family_name(family), row++, choose_family, family);
    }
    if (page == THEMES) {
        menu_button(list, menus[MAGIC].title, row++, go, MAGIC);
        menu_button(list, menus[HARMONIES].title, row, go, HARMONIES);
    }
    footer("Back", go, page == THEMES ? SETTINGS : THEMES);
}

static void choose_preview(lv_event_t *event)
{
    ui.index = (unsigned)choice(event);
    show_page(PREVIEW);
}

static void family_list(void)
{
    heading(mtg_theme_family_name(ui.family));
    lv_obj_t *list = scrolling_list(LIST_TOP);
    lv_obj_t *selected = NULL;
    unsigned count = mtg_theme_family_size(ui.family);
    for (unsigned i = 0; i < count; ++i) {
        mtg_theme_id_t id = mtg_theme_family_at(ui.family, i);
        lv_obj_t *row = value_row(list, mtg_theme_name(id), mtg_theme_detail(id), 0, i * ROW_STEP,
                                  WIDTH - MTG_SPACE_XS, ROW_H, id == ui.saved_theme,
                                  choose_preview, i);
        if (i == ui.index) selected = row;
    }
    if (selected) lv_obj_scroll_to_view(selected, LV_ANIM_OFF);
    footer("Back", go, family_parent());
}

static void move_preview(int delta)
{
    int count = (int)mtg_theme_family_size(ui.family);
    ui.index = (unsigned)(((int)ui.index + delta + count) % count);
    show_page(PREVIEW);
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
    if (LV_MAX(LV_ABS(dx), LV_ABS(dy)) < MTG_MIN_TOUCH) return;
    lv_indev_reset(pointer, lv_event_get_target(event));
    if (LV_ABS(dx) > LV_ABS(dy)) move_preview(dx < 0 ? 1 : -1);
}

static void take_theme(lv_event_t *event)
{
    (void)event;
    mtg_theme_id_t id = candidate();
    if (!ui.hooks.save_theme(id)) {
        show_error(device_group()->saved.joining ? "Waiting for group settings" : "Could not save theme");
        return;
    }
    ui.saved_theme = id;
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
    int title_y = MTG_SPACE_LG + MTG_SPACE_SM;
    text_box(ui.screen, mtg_theme_name(id), LEFT, title_y, WIDTH,
             MTG_PRIMARY_TOUCH_HEIGHT, MTG_SECTION_TITLE, 64);
    text_box(ui.screen, mtg_theme_detail(id), LEFT, title_y + MTG_PRIMARY_TOUCH_HEIGHT,
             WIDTH, MTG_MIN_TOUCH, MTG_CAPTION, 32);

    int y = MTG_SCREEN_SIZE / 2;
    int arrow_w = ROW_H;
    int mid_y = y + ROW_H / 2;
    int start = LEFT + arrow_w + MTG_SPACE_SM;
    int line_width = MTG_SCREEN_SIZE / 2 - MTG_SPACE_LG - start;
    for (int side = 0; side < 2; ++side) {
        int x = side ? MTG_SCREEN_SIZE - LEFT - arrow_w : LEFT;
        lv_obj_t *arrow = mtg_action(ui.screen, side ? ">" : "<", x, y, arrow_w, ROW_H,
                                     MTG_ACTION_PLAIN, step_preview, side ? 1 : -1);
        lv_obj_set_style_text_font(lv_obj_get_child(arrow, 0), MTG_FONT_HEADING, 0);
        lv_obj_t *line = mtg_divider_create(ui.screen, line_width);
        lv_obj_set_pos(line, side ? MTG_SCREEN_SIZE - start - line_width : start, mid_y);
    }
    char position[12];
    snprintf(position, sizeof(position), "%u/%u", ui.index + 1, mtg_theme_family_size(ui.family));
    text_box(ui.screen, position, MTG_SCREEN_SIZE / 2 - MTG_SPACE_LG, y,
             2 * MTG_SPACE_LG, ROW_H, MTG_CAPTION, 24);
    action_pair("Save", cancel_preview, take_theme);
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

static void group_action(lv_event_t *event)
{
    switch (choice(event)) {
    case 0:
        if (!device_group_create()) { show_error("Could not create group"); return; }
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
        if (!device_group_forget()) { show_error("Could not forget group"); return; }
        break;
    }
    show_page(GROUPS);
}

static void groups(void)
{
    const tracker_group_t *g = device_group();
    bool member = g->saved.id || g->saved.joining;
    heading("Groups");
    char status[80], detail[80];
    if (member) {
        snprintf(status, sizeof(status), "%s %s", g->saved.id ? "Member of" : "Joining", g->saved.name);
        snprintf(detail, sizeof(detail), "%016" PRIX64 "   %u nearby", g->saved.id ? g->saved.id :
                 g->saved.joining, group_peer_count(g));
    } else {
        snprintf(status, sizeof(status), "Standalone");
        snprintf(detail, sizeof(detail), "Create a group or join a nearby table");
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
    int y = MTG_SPACE_SM + ROW_H;
    text_box(ui.screen, status, LEFT, y, WIDTH, MTG_SPACE_LG, MTG_HEADING, 32);
    ui.detail = text_box(ui.screen, detail, LEFT, y + MTG_SPACE_LG, WIDTH, MTG_SPACE_LG, MTG_CAPTION, 24);
    static const char *const actions[] = {"Create", "Join", "Forget"};
    y += 2 * MTG_SPACE_LG;
    if (hint) {
        bool code = pair->state == PAIR_COMPARE;
        text_box(ui.screen, hint, LEFT, y, WIDTH, 32, code ? MTG_SECTION_NUMBER : MTG_CAPTION, code ? 32 : 24);
        y += 32;
    }
    int height = (footer_y() - MTG_SPACE_SM - y - 2 * MTG_SPACE_XS) / 3;
    for (unsigned i = 0; i < 3; ++i) {
        lv_obj_t *button = mtg_action(ui.screen, actions[i], LEFT, y, WIDTH, height,
                                      MTG_ACTION_PLAIN, group_action, i);
        bool available = i == 2 ? member : !member || (i == 1 && pair->state == PAIR_REQUEST);
        if (!available) mtg_button_disable(button);
        y += height + MTG_SPACE_XS;
    }
    footer("Back", go, SETTINGS);
}

static void join_selected(lv_event_t *event)
{
    unsigned slot = choice(event);
    // Bind to the identity rendered, even when a beacon expired during a press.
    if (slot < GROUP_NEARBY && device_group_join(ui.displayed[slot])) show_page(GROUPS);
    else show_error("Group unavailable. Try again");
}

static void discovery(void)
{
    const tracker_group_t *g = device_group();
    heading("Nearby groups");
    lv_obj_t *list = scrolling_list(LIST_TOP);
    unsigned row = 0;
    for (unsigned i = 0; i < GROUP_NEARBY; ++i) {
        ui.displayed[i] = g->nearby[i].id;
        if (!ui.displayed[i]) continue;
        char code[17];
        snprintf(code, sizeof(code), "%016" PRIX64, ui.displayed[i]);
        value_row(list, g->nearby[i].name, code, 0, row++ * ROW_STEP, WIDTH - MTG_SPACE_XS,
                  ROW_H, false, join_selected, i);
    }
    if (!row) {
        const char *detail = !device_group_storage_ok() ? "Storage unavailable" :
                             !device_group_radio_ok() ? "Radio unavailable. Retrying..." :
                             "Searching for groups...";
        text_box(list, detail, 0, MTG_SPACE_LG, WIDTH, ROW_H, MTG_CAPTION, 32);
    }
    footer("Back", go, GROUPS);
}

static void deny(lv_event_t *event)
{
    (void)event;
    bool ok = device_pair_decide(ui.pair_generation, NULL);
    show_page(GROUPS);
    if (!ok) show_error("Request changed. Review again");
}

static void request(void)
{
    heading("Join request");
    char peer[48];
    snprintf(peer, sizeof(peer), "Tracker %012" PRIX64, device_pair_status()->peer);
    int y = LIST_TOP;
    text_box(ui.screen, peer, LEFT, y, WIDTH, ROW_H, MTG_HEADING, 32);
    text_box(ui.screen, "Approve only a tracker you trust.\nIt gets group Wi-Fi passwords\nand can approve other trackers.",
             LEFT, y + ROW_H, WIDTH, ROW_H * 2, MTG_CAPTION, 24);
    y = footer_y() - MTG_SPACE_SM - ROW_H;
    lv_obj_t *no = mtg_action(ui.screen, "Deny", LEFT, y, MTG_PAIR_WIDTH, ROW_H, MTG_ACTION_PLAIN, deny, 0);
    lv_obj_t *yes = mtg_action(ui.screen, "Enter code", RIGHT_HALF, y, MTG_PAIR_WIDTH, ROW_H,
                               MTG_ACTION_PRIMARY, go, JOIN_CODE);
    mtg_guard_action_pair(no, yes);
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
    else show_page(ui.page == JOIN_CODE ? GROUPS : WIFI);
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
    ui.selected = (wifi_network_t){0};
    show_page(NETWORK_NAME);
}

static const char *enter_password(const char *name)
{
    // Keep a draft until Connect. Back can edit the name without keeping
    // the password or changing the currently saved network.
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
    if (error) {
        show_page(WIFI);
        show_error(error);
    }
}

static void enter_network(void)
{
    char ssid[33];
    display_ssid(ssid, &ui.selected);
    if (ui.page == PASSWORD || ui.page == HIDDEN_PASSWORD) {
        password_ui_draw(ui.screen, ENTRY_PASSWORD, ssid,
                         ui.page == HIDDEN_PASSWORD ? "Back" : "Cancel", connect_network, cancel_private);
        return;
    }
    heading("Open network");
    text_box(ui.screen, ssid, LEFT, LIST_TOP, WIDTH, ROW_H, MTG_HEADING, 32);
    text_box(ui.screen, "No password or Wi-Fi encryption", LEFT, LIST_TOP + ROW_H, WIDTH, ROW_H, MTG_CAPTION, 24);
    action_pair("Connect", cancel_private, connect_open);
}

static void select_network(lv_event_t *event)
{
    const wifi_status_t *status = device_wifi_status();
    unsigned index = choice(event);
    if (status->generation != ui.wifi_generation || index >= status->count) return;
    ui.selected = status->aps[index];
    show_page(ui.selected.open ? OPEN_NETWORK : PASSWORD);
}

static void scan(lv_event_t *event)
{
    (void)event;
    if (!device_wifi_scan()) { show_error("Scan unavailable. Try again"); return; }
    show_page(NETWORKS);
}

static void empty_scan(const wifi_status_t *s, int top)
{
    const bool filtered = s->unsupported_count || s->outside_count;
    const char *summary = s->scan_error ? "Scan failed. Try again" :
                          filtered ? "No networks to list" :
                          s->unnamed_count ? "Only hidden networks found" : "No networks detected";
    ui.detail = text_box(ui.screen, summary, LEFT, top, WIDTH, MTG_SPACE_LG, MTG_HEADING, 24);
    top += MTG_SPACE_LG;
    const int button_y = footer_y() - MTG_SPACE_SM - ROW_H;
    const int hint_h = ROW_H;
    const int hint_y = button_y - MTG_SPACE_XS - hint_h;
    if (!s->scan_error && filtered) {
        // These are scan records, so two radios with the same name can
        // contribute twice. Show each reason present, without naming an AP.
        const struct { const char *label; unsigned count; } reasons[] = {
            {"Unsupported security", s->unsupported_count},
            {"Unsupported channel", s->outside_count},
            {"Hidden names", s->unnamed_count},
        };
        int height = ROW_H / 2 + MTG_SPACE_XS;
        int rows = !!s->unsupported_count + !!s->outside_count + !!s->unnamed_count;
        int y = top + (hint_y - top - rows * height) / 2;
        for (unsigned i = 0; i < sizeof(reasons) / sizeof(reasons[0]); ++i) {
            if (!reasons[i].count) continue;
            char text[48];
            snprintf(text, sizeof(text), "%s (%u)", reasons[i].label, reasons[i].count);
            text_box(ui.screen, text, LEFT, y, WIDTH, height, MTG_CAPTION, 24);
            y += height;
        }
    } else if (!s->scan_error) {
        const char *hint = s->unnamed_count ? "Match capitals and spaces" : "Move closer and scan again";
        text_box(ui.screen, hint, LEFT, top, WIDTH, hint_y - top, MTG_CAPTION, 24);
    }
    text_box(ui.screen, "For hidden WPA2 Personal,\nenter the exact name.",
             LEFT, hint_y, WIDTH, hint_h, MTG_CAPTION, 24);
    mtg_action(ui.screen, "Hidden network", LEFT, button_y, WIDTH, ROW_H, MTG_ACTION_PRIMARY, hidden_network, 0);
}

static void networks(void)
{
    const wifi_status_t *s = device_wifi_status();
    heading("2.4 GHz networks");
    int top = MTG_SPACE_SM + ROW_H;
    if (!s->scanning && (s->scan_error || !s->count)) {
        empty_scan(s, top);
    } else {
        ui.detail = text_box(ui.screen, s->scanning ? "Searching..." : "Choose a network",
                             LEFT, top, WIDTH, MTG_SPACE_LG, MTG_CAPTION, 24);
        lv_obj_t *list = scrolling_list(top + MTG_SPACE_LG);
        for (unsigned i = 0; !s->scanning && i < s->count; ++i) {
            const wifi_network_t *ap = &s->aps[i];
            char ssid[33], detail[48];
            display_ssid(ssid, ap);
            snprintf(detail, sizeof(detail), "Channel %u   %02X%02X%02X   %s", ap->channel,
                     ap->bssid[3], ap->bssid[4], ap->bssid[5], ap->open ? "Open" : "Password");
            value_row(list, ssid, detail, 0, i * ROW_STEP, WIDTH - MTG_SPACE_XS, ROW_H, false, select_network, i);
        }
    }
    lv_obj_t *back = mtg_action(ui.screen, "Back", LEFT, footer_y(), MTG_PAIR_WIDTH, FOOTER_H,
                                MTG_ACTION_PLAIN, go, WIFI);
    lv_obj_t *again = mtg_action(ui.screen, "Scan again", RIGHT_HALF, footer_y(), MTG_PAIR_WIDTH, FOOTER_H,
                                 MTG_ACTION_ACCENT_TEXT, scan, 0);
    if (s->scanning) mtg_button_disable(again);
    mtg_guard_action_pair(back, again);
}

static void edit_password(lv_event_t *event)
{
    (void)event;
    const wifi_network_t *saved = device_wifi_saved();
    if (!saved || saved->open || device_wifi_status()->generation != ui.wifi_generation ||
        device_group()->generation != ui.generation) return;
    ui.selected = *saved;
    show_page(PASSWORD);
}

static void set_wifi(lv_event_t *event)
{
    if (choice(event) ? device_wifi_resume() : device_wifi_off()) show_page(WIFI);
    else show_error("Could not save Wi-Fi setting");
}

static void wifi(void)
{
    const wifi_status_t *s = device_wifi_status();
    const wifi_network_t *saved = device_wifi_saved();
    bool enabled = device_wifi_enabled();
    heading("Wi-Fi");
    char ssid[33] = "No network selected", status[64];
    if (saved) display_ssid(ssid, saved);
    int y = MTG_SPACE_SM + ROW_H;
    int title_h = ROW_H / 2, line_h = MTG_SPACE_LG / 2;
    text_box(ui.screen, ssid, LEFT, y, WIDTH, title_h, MTG_HEADING, 24);
    if (enabled && s->state == NET_ONLINE)
        snprintf(status, sizeof(status), "IP %s   Channel %u", s->ip, s->channel);
    else snprintf(status, sizeof(status), "%s", wifi_summary());
    y += title_h;
    ui.detail = text_box(ui.screen, status, LEFT, y, WIDTH, title_h, MTG_CAPTION, 24);
    y += title_h;
    uint64_t mac = device_group()->device;
    char station[32];
    snprintf(station, sizeof(station), "MAC %02X:%02X:%02X:%02X:%02X:%02X",
             (unsigned)(mac >> 40) & 255, (unsigned)(mac >> 32) & 255, (unsigned)(mac >> 24) & 255,
             (unsigned)(mac >> 16) & 255, (unsigned)(mac >> 8) & 255, (unsigned)mac & 255);
    text_box(ui.screen, mac ? station : "Station unavailable", LEFT, y, WIDTH, line_h, MTG_CAPTION, 16);
    y += line_h;
    pair_state_t pair = device_pair_status()->state;
    bool trusted = pair == PAIR_TRUSTED || pair == PAIR_REQUEST || (pair == PAIR_WAIT && device_group()->saved.id);
    bool joining = device_group()->saved.joining != 0;
    text_box(ui.screen, joining ? "Finish Join before choosing a network" :
             trusted ? "Wi-Fi passwords go to trusted members" : "You can play without Wi-Fi",
             LEFT, y, WIDTH, line_h, MTG_CAPTION, 16);
    y += line_h + MTG_SPACE_XS;
    int h = (footer_y() - y - 3 * MTG_SPACE_XS) / 3;
    lv_obj_t *find = mtg_action(ui.screen, "Find network", LEFT, y, WIDTH, h, MTG_ACTION_PLAIN, scan, 0);
    y += h + MTG_SPACE_XS;
    lv_obj_t *hidden = mtg_action(ui.screen, "Hidden network", LEFT, y, WIDTH, h,
                                  MTG_ACTION_PLAIN, hidden_network, 0);
    if (joining) {
        mtg_button_disable(find);
        mtg_button_disable(hidden);
    }
    y += h + MTG_SPACE_XS;
    bool can_edit = saved && !saved->open;
    lv_obj_t *toggle = mtg_action(ui.screen, enabled ? "Turn off Wi-Fi" : "Resume Wi-Fi",
                                  can_edit ? RIGHT_HALF : LEFT, y, can_edit ? MTG_PAIR_WIDTH : WIDTH,
                                  h, MTG_ACTION_PLAIN, set_wifi, !enabled);
    if (can_edit) {
        lv_obj_t *edit = mtg_action(ui.screen, "Change password", LEFT, y, MTG_PAIR_WIDTH, h,
                                    MTG_ACTION_PLAIN, edit_password, 0);
        mtg_guard_action_pair(edit, toggle);
    }
    footer("Back", go, SETTINGS);
}

static void show_page(settings_page_t page)
{
    const pair_status_t *pair = device_pair_status();
    if ((page == REQUEST || page == JOIN_CODE) &&
        (pair->state != PAIR_REQUEST || pair->generation != ui.pair_generation)) page = GROUPS;
    if (ui.page != page && (ui.page == PASSWORD || ui.page == JOIN_CODE ||
                            ui.page == NETWORK_NAME || ui.page == HIDDEN_PASSWORD)) password_ui_clear();
    if (page == WIFI) ui.selected = (wifi_network_t){0};
    if (ui.page == DISCOVERY && page != DISCOVERY) device_group_discover(false);
    if (page != BRIGHTNESS) ui.brightness_draft = false;
    ui.generation = device_group()->generation;
    ui.wifi_generation = device_wifi_status()->generation;
    ui.pair_generation = pair->generation;
    ui.radio_ok = device_group_radio_ok();
    ui.storage_ok = device_group_storage_ok();
    // Built-in LVGL widgets copy the preview colors into their local styles.
    // Drawing an off-screen game page still uses the saved theme.
    mtg_theme_preview(page == PREVIEW ? candidate() : ui.saved_theme);
    lv_obj_clean(ui.screen);
    mtg_style_screen(ui.screen);
    ui.page = page;
    ui.error_label = NULL;
    ui.notice = NULL;
    switch (page) {
    case SETTINGS: home(); break;
    case GROUPS: groups(); break;
    case DISCOVERY: discovery(); break;
    case REQUEST: request(); break;
    case JOIN_CODE:
        password_ui_draw(ui.screen, ENTRY_JOIN_CODE, "Enter the new tracker's code", "Cancel", approve, cancel_private);
        break;
    case WIFI: wifi(); break;
    case NETWORKS: networks(); break;
    case NETWORK_NAME:
        password_ui_draw(ui.screen, ENTRY_NETWORK_NAME, ui.selected.ssid, "Cancel", enter_password, cancel_private);
        break;
    case HIDDEN_PASSWORD:
    case PASSWORD:
    case OPEN_NETWORK: enter_network(); break;
    case BRIGHTNESS: brightness(); break;
    case THEMES:
    case MAGIC:
    case HARMONIES: categories(page); break;
    case FAMILY_LIST: family_list(); break;
    case PREVIEW: preview(); break;
    }
    // A second pointer report can reach these controls before the next frame.
    lv_obj_update_layout(ui.screen);
    mtg_theme_preview(MTG_THEME_INVALID);
}

lv_obj_t *settings_ui_create(uint8_t saved_theme, uint8_t saved_brightness,
                             const settings_ui_callbacks_t *callbacks)
{
    password_ui_clear();
    ui.page = SETTINGS;
    ui.screen = mtg_screen_create();
    ui.saved_theme = saved_theme;
    ui.saved_brightness = ui.live_brightness = saved_brightness;
    ui.hooks = *callbacks;
    lv_obj_set_press_lock(ui.screen, true);
    lv_obj_add_event_cb(ui.screen, preview_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(ui.screen, preview_touch, LV_EVENT_RELEASED, NULL);
    show_page(SETTINGS);
    return ui.screen;
}

bool settings_ui_brightness_preview(void)
{
    return ui.page == BRIGHTNESS && ui.brightness_draft;
}

void settings_ui_refresh(void)
{
    if (!ui.screen) return;
    if (ui.page == SETTINGS) refresh_progress();
    const tracker_group_t *g = device_group();
    device_settings_t saved = device_settings_get();
    bool prefs = saved.theme_id != ui.saved_theme || saved.brightness != ui.saved_brightness;
    bool status = ui.generation != g->generation || ui.radio_ok != device_group_radio_ok() ||
                  ui.storage_ok != device_group_storage_ok();
    bool wifi_change = ui.wifi_generation != device_wifi_status()->generation;
    bool pair_change = ui.pair_generation != device_pair_status()->generation;
    if (!prefs && !status && !wifi_change && !pair_change) return;
    // Never discard a pressed control underneath the finger.
    for (lv_indev_t *p = lv_indev_get_next(NULL); p; p = lv_indev_get_next(p))
        if (lv_indev_get_state(p) == LV_INDEV_STATE_PRESSED) return;
    if (!settings_ui_brightness_preview()) ui.live_brightness = saved.brightness;
    ui.saved_theme = saved.theme_id;
    ui.saved_brightness = saved.brightness;
    bool redraw = prefs || (status && (ui.page == SETTINGS || ui.page == GROUPS || ui.page == DISCOVERY || ui.page == WIFI)) ||
                  (wifi_change && (ui.page == SETTINGS || ui.page == WIFI || ui.page == NETWORKS)) ||
                  (pair_change && (ui.page == SETTINGS || ui.page == GROUPS || ui.page == REQUEST ||
                                   ui.page == JOIN_CODE || ui.page == WIFI));
    if (redraw) {
        const char *notice = ui.notice;
        show_page(ui.page);
        // A reloaded membership can change both the saved theme and the
        // pairing generation. Keep an editor's own Save error visible.
        bool stale = (ui.page == DISCOVERY && !g->storage_error) ||
                     (ui.page == GROUPS && pair_change) ||
                     ((ui.page == WIFI || ui.page == NETWORKS) && wifi_change);
        if (notice && !stale) show_error(notice);
    } else {
        ui.generation = g->generation;
        ui.wifi_generation = device_wifi_status()->generation;
        ui.pair_generation = device_pair_status()->generation;
        ui.radio_ok = device_group_radio_ok();
        ui.storage_ok = device_group_storage_ok();
    }
}
