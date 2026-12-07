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
    mtg_label_box_t heading, subject, status;
    lv_obj_t *keys, *erase, *leave, *preview;
    bool return_to_name, reveal;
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
    editor.reveal = false;
    editor.submit = NULL;
    board_touch_private(false);
}

static void refresh_preview(void)
{
    lv_obj_t *viewport = lv_obj_get_parent(editor.preview);
    // Borrow the same zeroed-on-exit draft. Never copy a password into a
    // label's heap buffer, and detach even that reference when hidden.
    lv_label_set_text_static(editor.preview, editor.reveal ? editor.draft : "");
    lv_obj_set_hidden(editor.subject.label, editor.reveal);
    lv_obj_set_hidden(viewport, !editor.reveal);
    if (!editor.reveal) return;
    // Follow edits at the end. A horizontal drag can inspect earlier keys.
    lv_obj_update_layout(viewport);
    lv_obj_scroll_to_x(viewport, lv_obj_get_width(editor.preview), LV_ANIM_OFF);
}

static void password_heading(void)
{
    // Keep the network visible while its usual row displays the password.
    mtg_label_box_set_text(&editor.heading, editor.reveal ? lv_label_get_text(editor.subject.label)
                                                         : fields[ENTRY_PASSWORD].title);
}

static void toggle_password(lv_event_t *event)
{
    editor.reveal = !editor.reveal;
    mtg_action_set_text(lv_event_get_current_target(event), editor.reveal ? "Hide" : "Show");
    password_heading();
    refresh_preview();
}

static void password_controls(lv_obj_t *screen)
{
    const mtg_label_box_t *row = &editor.subject;
    int toggle_width = LV_MAX(MTG_MIN_TOUCH, row->width / 3);
    int title_width = row->width - toggle_width - MTG_ACTION_GAP;
    editor.heading = mtg_label_box(screen, row->left, MTG_TITLE_TOP, title_width, MTG_TITLE_HEIGHT,
                                   MTG_SECTION_TITLE, true);
    password_heading();
    mtg_action(screen, editor.reveal ? "Hide" : "Show", row->left + row->width - toggle_width,
               MTG_TITLE_TOP, toggle_width, MTG_TITLE_HEIGHT, MTG_ACTION_PLAIN, toggle_password, 0);

    lv_obj_t *viewport = lv_obj_create(screen);
    lv_obj_remove_style_all(viewport);
    lv_obj_set_pos(viewport, row->left, row->top);
    lv_obj_set_size(viewport, row->width, row->height);
    lv_obj_set_scroll_dir(viewport, LV_DIR_HOR);
    lv_obj_set_scroll_elastic(viewport, false);
    lv_obj_set_scroll_momentum(viewport, false);
    editor.preview = mtg_label_box(viewport, 0, 0, row->width, row->height, MTG_VALUE, false).label;
    lv_label_set_long_mode(editor.preview, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_width(editor.preview, LV_SIZE_CONTENT);
    lv_obj_set_style_min_width(editor.preview, lv_pct(100), 0);
    lv_obj_align(editor.preview, LV_ALIGN_LEFT_MID, 0, 0);
    refresh_preview();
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
    if (editor.kind == ENTRY_PASSWORD && editor.reveal) refresh_preview();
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
    if (kind != ENTRY_PASSWORD) mtg_page_heading(screen, fields[kind].title);
    int y = MTG_KEY_CONTENT_TOP;
    editor.subject = mtg_page_caption(screen, y, MTG_CAPTION_HEIGHT, MTG_VALUE, subject);
    if (kind == ENTRY_PASSWORD) password_controls(screen);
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
