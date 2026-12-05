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
    lv_obj_t *keys, *erase, *leave;
    bool return_to_name;
} editor;

static const char *leave_label(void)
{
    // Going back to a hidden name preserves it. Leaving a typed password
    // discards the password. Leaving any other entry aborts its operation.
    return editor.return_to_name && !editor.length ? "Back" : "Cancel";
}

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
    lv_obj_set_state(editor.erase, LV_STATE_DISABLED, !editor.length);
    if (editor.return_to_name) mtg_action_set_text(editor.leave, leave_label());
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
    static const char *const alternate[] = {"ABC", "abc", "More", "Less"};
    bool symbols = editor.layout >= 2;
    const keyboard_key_t controls[] = {
        {alternate[editor.layout], change, editor.layout ^ 1},
        {symbols ? "abc" : "123", change, symbols ? 0 : 2},
        {"Space", type, ' '},
        {"Erase", type, 0},
    };
    const keyboard_key_t keypad[] = {{0}, {"0", type, '0'}, {"Erase", type, 0}};
    keyboard_key_grid(keys, 0, lv_obj_get_height(keys), rows[code ? 4 : editor.layout], 3,
                      type, code ? keypad : controls, code ? 3 : 4);
    // Both layouts put Erase last.
    editor.erase = lv_obj_get_child(keys, -1);
    lv_obj_set_state(editor.erase, LV_STATE_DISABLED, !editor.length);
    lv_obj_update_layout(keys);
}

void password_ui_draw(lv_obj_t *screen, entry_kind_t kind, const char *subject,
                      bool return_to_name, password_submit_t callback, lv_event_cb_t back)
{
    board_touch_private(true);
    // Back restores just the name. A theme redraw must preserve edits,
    // including the case where the user erased the entire name.
    if (!editor.submit && kind == ENTRY_NETWORK_NAME)
        editor.length = snprintf(editor.draft, sizeof(editor.draft), "%.32s", subject);
    editor.kind = kind;
    editor.submit = callback;
    editor.return_to_name = return_to_name;
    mtg_page_heading(screen, fields[kind].title);
    int y = MTG_KEY_CONTENT_TOP;
    editor.subject = mtg_page_caption(screen, y, MTG_CAPTION_HEIGHT, MTG_VALUE, subject);
    y += MTG_CAPTION_HEIGHT;
    editor.status = mtg_page_caption(screen, y, MTG_CAPTION_HEIGHT, MTG_CAPTION, "");
    show_length();
    y += MTG_CAPTION_HEIGHT + MTG_KEY_GAP;
    editor.keys = lv_obj_create(screen);
    lv_obj_remove_style_all(editor.keys);
    lv_obj_set_scrollable(editor.keys, false);
    lv_obj_set_pos(editor.keys, 0, y);
    lv_obj_set_size(editor.keys, lv_obj_get_content_width(screen),
                    mtg_action_y(screen, 0) - MTG_KEY_FOOTER_GAP - y);
    lv_obj_update_layout(editor.keys);
    draw_keys();
    editor.leave = mtg_footer_action(screen, leave_label(), MTG_SLOT_LEFT, MTG_ACTION_PLAIN, back, 0);
    mtg_footer_action(screen, fields[kind].action, MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, submit, 0);
}
