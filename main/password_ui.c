#include "password_ui.h"
#include "board_touch.h"
#include "keyboard_ui.h"
#include "ui_theme.h"
#include <stdio.h>
#include <string.h>

static const struct {
    const char *title, *action;
    unsigned limit;
} fields[] = {
    [ENTRY_NETWORK_NAME] = {"Hidden network name", "Next", 32},
    [ENTRY_PASSWORD] = {"Password", "Connect", 64},
    [ENTRY_JOIN_CODE] = {"Join code", "Approve", 8},
};

static struct {
    char draft[65];
    unsigned length, layout;
    entry_kind_t kind;
    password_submit_t submit;
    mtg_label_box_t subject, status;
    lv_obj_t *keys;
} editor;

void password_ui_clear(void)
{
    volatile char *p = editor.draft;
    for (size_t i = 0; i < sizeof(editor.draft); ++i) p[i] = 0;
    editor.length = editor.layout = 0;
    editor.submit = NULL;
    board_touch_private(false);
}

static void show_length(void)
{
    char label[48];
    if (editor.kind == ENTRY_NETWORK_NAME) {
        // Quotes make leading and trailing spaces visible. Keep the original
        // bytes for connection, including spaces, case and punctuation.
        char name[35];
        snprintf(name, sizeof(name), "\"%.32s\"", editor.draft);
        mtg_label_box_set_text(&editor.subject, editor.length ? name : "Enter the exact name (SSID)");
        if (editor.length) snprintf(label, sizeof(label), "%u of 32   Match capitals and spaces", editor.length);
        else snprintf(label, sizeof(label), "2.4 GHz   WPA2 Personal");
    } else if (editor.kind == ENTRY_JOIN_CODE) snprintf(label, sizeof(label), "%u of 8 digits", editor.length);
    else if (!editor.length) snprintf(label, sizeof(label), "8-63 characters or 64 hex digits");
    else snprintf(label, sizeof(label), "%u character%s entered", editor.length, editor.length == 1 ? "" : "s");
    mtg_label_box_set_text(&editor.status, label);
}

static void type(lv_event_t *event)
{
    char c = (char)(intptr_t)lv_event_get_user_data(event);
    if (!c) {
        if (editor.length) editor.draft[--editor.length] = 0;
    } else if (editor.length < fields[editor.kind].limit) {
        editor.draft[editor.length++] = c;
    } else {
        mtg_label_box_set_text(&editor.status, "Full. Erase to change");
        return;
    }
    show_length();
}

static void submit(lv_event_t *event)
{
    (void)event;
    const char *error = NULL;
    if (editor.kind == ENTRY_NETWORK_NAME && !editor.length) error = "Enter the network name";
    else if (editor.kind == ENTRY_JOIN_CODE && editor.length != 8) error = "Enter all 8 digits";
    else if (editor.kind == ENTRY_PASSWORD && editor.length < 8) error = "Enter at least 8 characters";
    else if (editor.kind == ENTRY_PASSWORD && editor.length == 64 &&
             strspn(editor.draft, "0123456789abcdefABCDEF") != 64) error = "64 characters must be hexadecimal";
    if (!error) error = editor.submit(editor.draft);
    if (error) mtg_label_box_set_text(&editor.status, error);
}

static void draw_keys(void);

static void change(lv_event_t *event)
{
    editor.layout = (unsigned)(intptr_t)lv_event_get_user_data(event);
    draw_keys();
}

static void draw_keys(void)
{
    static const char *const rows[][3] = {
        {"qwertyuiop", "asdfghjkl", "zxcvbnm"},
        {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"},
        {"1234567890", "-/:;()$&@\"", ".,?!'#+="},
        {"1234567890", "[]{}%^*~`", "_\\|<>"},
        {"123", "456", "789"},
    };
    lv_obj_t *keys = editor.keys;
    bool code = editor.kind == ENTRY_JOIN_CODE;
    lv_obj_clean(keys);
    int y = lv_obj_get_height(keys) - MTG_MIN_TOUCH;
    keyboard_key_grid(keys, 0, y - MTG_KEY_GAP, rows[code ? 4 : editor.layout], 3, type);
    int width = MTG_SCREEN_SIZE - 2 * MTG_KEY_MARGIN;
    int step = width / (code ? 3 : 4);
    int x = MTG_KEY_MARGIN;
    int w = step - MTG_KEY_GAP;
    if (code) {
        x += step;
        mtg_action(keys, "0", x, y, w, MTG_MIN_TOUCH, MTG_ACTION_PLAIN, type, '0');
    } else {
        static const char *const alternate[] = {"ABC", "abc", "More", "Less"};
        mtg_action(keys, alternate[editor.layout], x, y, w, MTG_MIN_TOUCH,
                   MTG_ACTION_ACCENT_TEXT, change, editor.layout ^ 1);
        x += step;
        bool symbols = editor.layout >= 2;
        mtg_action(keys, symbols ? "abc" : "123", x, y, w, MTG_MIN_TOUCH,
                   MTG_ACTION_ACCENT_TEXT, change, symbols ? 0 : 2);
        x += step;
        mtg_action(keys, "Space", x, y, w, MTG_MIN_TOUCH, MTG_ACTION_PLAIN, type, ' ');
    }
    mtg_action(keys, "Erase", x + step, y, w, MTG_MIN_TOUCH, MTG_ACTION_ACCENT_TEXT, type, 0);
    lv_obj_update_layout(keys);
}

void password_ui_draw(lv_obj_t *screen, entry_kind_t kind, const char *subject,
                      const char *back_label, password_submit_t callback, lv_event_cb_t back)
{
    board_touch_private(true);
    // Back restores just the name. A theme redraw must preserve edits,
    // including the case where the user erased the entire name.
    if (!editor.submit && kind == ENTRY_NETWORK_NAME)
        editor.length = snprintf(editor.draft, sizeof(editor.draft), "%.32s", subject);
    editor.kind = kind;
    editor.submit = callback;
    int footer = mtg_footer_y(lv_obj_get_content_height(screen), MTG_MIN_TOUCH);
    int y = MTG_SPACE_SM;
    mtg_page_caption(screen, y, MTG_SPACE_LG, MTG_SECTION_TITLE, fields[kind].title);
    y += MTG_SPACE_LG;
    editor.subject = mtg_page_caption(screen, y, MTG_SPACE_LG, MTG_HEADING, subject);
    y += MTG_SPACE_LG;
    editor.status = mtg_page_caption(screen, y, MTG_SPACE_LG, MTG_CAPTION, "");
    show_length();
    y += MTG_SPACE_LG + MTG_SPACE_XS;
    editor.keys = lv_obj_create(screen);
    lv_obj_remove_style_all(editor.keys);
    lv_obj_set_scrollable(editor.keys, false);
    lv_obj_set_pos(editor.keys, 0, y);
    lv_obj_set_size(editor.keys, MTG_SCREEN_SIZE, footer - MTG_SPACE_XS - y);
    lv_obj_update_layout(editor.keys);
    draw_keys();
    lv_obj_t *left = mtg_action(screen, back_label, MTG_SPACE_LG, footer, MTG_PAIR_WIDTH,
                                MTG_MIN_TOUCH, MTG_ACTION_PLAIN, back, 0);
    lv_obj_t *right = mtg_action(screen, fields[kind].action, MTG_SPACE_LG + MTG_PAIR_WIDTH + MTG_SPACE_SM,
                                 footer, MTG_PAIR_WIDTH, MTG_MIN_TOUCH, MTG_ACTION_PRIMARY, submit, 0);
    mtg_guard_action_pair(left, right);
}
