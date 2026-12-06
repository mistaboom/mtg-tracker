#include "keyboard_ui.h"
#include "board_diagnostics.h"
#include "ui_theme.h"
#include <string.h>

static lv_obj_t *screen;
static keyboard_t search;
static const char *search_title;
static const vocabulary_t *review_entry;
static unsigned review_actions;
static entry_action_t apply_entry;
static void (*cancel_search)(void);
static void (*choose_none)(void);
static matches_t matches;
static lv_obj_t *suggestions[MATCH_PAGE], *edit_key;
static mtg_label_box_t error_message;

static void cancel(lv_event_t *e) { (void)e; cancel_search(); }

static void back(lv_event_t *e)
{
    (void)e;
    if (choose_none && !review_entry && !search.preview && !*search.typed && !search.offset) {
        choose_none();
        return;
    }
    if (review_entry) review_entry = NULL;
    else keyboard_back(&search);
    keyboard_draw();
}

static void return_to_search(lv_event_t *e)
{
    (void)e;
    keyboard_draw();
}

void keyboard_show_error(const char *message)
{
    lv_obj_clean(screen);
    error_message = mtg_notice(screen, message, return_to_search);
    lv_obj_null_on_delete(&error_message.label);
    lv_obj_update_layout(screen);
}

static void dispatch(const vocabulary_t *entry, unsigned action)
{
    const char *error = apply_entry(entry, action);
    if (error) keyboard_show_error(error);
}

static void select_option(const vocabulary_t *entry, unsigned actions)
{
    if (!actions) return;
    if ((actions & (actions - 1)) == 0) {
        dispatch(entry, actions);
        return;
    }
    review_entry = entry;
    review_actions = actions;
    keyboard_draw();
}

static void choose(lv_event_t *e)
{
    const vocabulary_t *entry = search.preview;
    if (!entry) entry = matches.page[(intptr_t)lv_event_get_user_data(e)];
    unsigned actions = search.pool.actions_for(entry);
    select_option(entry, actions);
}

static void next_page(lv_event_t *e);

static void draw_suggestions(bool create_more)
{
    int width = lv_obj_get_content_width(screen);
    int inset = mtg_action_inset(width);
    int span = width - 2 * inset;
    int more = matches.total > MATCH_PAGE ? LV_MAX(MTG_MIN_TOUCH, span / 4) : 0;
    for (size_t i = 0; i < MATCH_PAGE; ++i) {
        int y = MTG_KEY_CONTENT_TOP + i * (MTG_ACTION_HEIGHT + MTG_KEY_GAP);
        suggestions[i] = matches.page[i]
            ? mtg_action(screen, matches.page[i]->name, inset, y,
                         more ? span - more - MTG_ACTION_GAP : span, MTG_ACTION_HEIGHT,
                         MTG_ACTION_ACCENT_TEXT, choose, i)
            : NULL;
    }
    if (more && create_more) {
        int height = MTG_KEY_TOP - MTG_KEY_GAP - MTG_KEY_CONTENT_TOP;
        mtg_action(screen, "More", width - inset - more,
                   MTG_KEY_CONTENT_TOP + (height - MTG_ACTION_HEIGHT) / 2,
                   more, MTG_ACTION_HEIGHT, MTG_ACTION_PLAIN, next_page, 0);
    }
}

static void update_empty_search(void)
{
    mtg_action_set_text(edit_key, search.offset ? "First page" : choose_none ? "None" : "Erase");
    lv_obj_set_state(edit_key, LV_STATE_DISABLED, !search.offset && !choose_none);
}

static void next_page(lv_event_t *e)
{
    (void)e;
    search.offset += MATCH_PAGE;
    if (search.offset >= matches.total) search.offset = 0;
    keyboard_search(&search, &matches);
    for (size_t i = 0; i < MATCH_PAGE; ++i) {
        if (suggestions[i]) lv_obj_delete(suggestions[i]);
    }
    draw_suggestions(false);
    if (!*search.typed) update_empty_search();
    lv_obj_update_layout(screen);
}

static void apply(lv_event_t *e)
{
    dispatch(review_entry, (unsigned)(uintptr_t)lv_event_get_user_data(e));
}

static void key_click(lv_event_t *e)
{
    if (keyboard_type(&search, (char)(intptr_t)lv_event_get_user_data(e))) keyboard_draw();
}

static void draw_keys(int footer_y)
{
    // Compact each original row, then split the entire grid among nonempty rows.
    // A branch with only one key in a row gets that row's full hit rectangle.
    char other[48];
    size_t n = 0;
    for (int c = 32; c < 127; ++c) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) continue;
        if (matches.next[c]) other[n++] = (char)c;
    }
    other[n] = 0;
    const char *rows[] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM", other};
    char kept[4][48] = {{0}};
    const char *visible[4];
    for (int r = 0; r < 4; ++r) {
        unsigned count = 0;
        for (const char *p = rows[r]; *p; ++p) {
            char c = *p;
            char lower = c >= 'A' && c <= 'Z' ? c + 'a'-'A' : c;
            if (matches.next[(int)lower]) kept[r][count++] = c;
        }
        visible[r] = kept[r];
    }
    keyboard_key_grid(screen, MTG_KEY_TOP, footer_y - MTG_KEY_FOOTER_GAP, visible, 4, key_click, NULL, 0);
}

static void grid_key(lv_obj_t *parent, int width, int column, int columns, int y, int h,
                     const char *label, lv_event_cb_t click, intptr_t value)
{
    // Count gaps only between keys, so both outside edges have the same inset.
    int stride = width + MTG_KEY_GAP;
    int left = stride * column / columns;
    int right = stride * (column + 1) / columns - MTG_KEY_GAP;
    mtg_action(parent, label, MTG_KEY_MARGIN + left, y, right - left, h, MTG_ACTION_PLAIN, click, value);
}

void keyboard_key_grid(lv_obj_t *parent, int top, int bottom, const char *const rows[],
                       size_t count, lv_event_cb_t click, const keyboard_key_t extra[], int columns)
{
    unsigned first = lv_obj_get_child_count(parent);
    int active = columns ? 1 : 0;
    for (size_t r = 0; r < count; ++r)
        if (*rows[r]) ++active;
    const int width = lv_obj_get_content_width(parent) - 2 * MTG_KEY_MARGIN;
    const int space = bottom - top - (active - 1) * MTG_KEY_GAP;
    int row = 0;
    for (size_t r = 0; r < count; ++r) {
        int keys = strlen(rows[r]);
        if (!keys) continue;
        int offset = space * row / active;
        int y = top + offset + row * MTG_KEY_GAP;
        int h = space * ++row / active - offset;
        for (int j = 0; j < keys; ++j) {
            char c = rows[r][j], label[2] = {c, 0};
            grid_key(parent, width, j, keys, y, h, c == ' ' ? "Space" : label, click, c);
        }
    }
    if (columns) {
        int y = top + space * row / active + row * MTG_KEY_GAP;
        for (int j = 0; j < columns; ++j)
            if (extra[j].label)
                grid_key(parent, width, j, columns, y, bottom - y, extra[j].label, extra[j].click, extra[j].value);
    }
    mtg_style_keyboard_keys(parent, first);
}

static void action_row(const char *title, unsigned flag, int *y)
{
    mtg_row_action(screen, title, *y, MTG_SLOT_FULL, MTG_ACTION_PLAIN, apply, flag);
    *y += MTG_ROW_STEP;
}

static void draw(void)
{
    lv_obj_clean(screen);
    const char *name = search.typed;
    const char *title = review_entry ? review_entry->name : *name ? name : search_title;
    mtg_page_heading(screen, title);
    if (review_entry) {
        int y = MTG_LIST_TOP;
        if (review_actions & VOC_CREATURE) action_row("Creature", VOC_CREATURE, &y);
        if (review_actions & VOC_QUANTITY) action_row("Noncreature", VOC_QUANTITY, &y);
        if (review_actions & VOC_ABILITY) action_row("Add ability", VOC_ABILITY, &y);
        if (review_actions & VOC_COUNTER) action_row("Add counter", VOC_COUNTER, &y);
    } else if (search.preview) {
        mtg_row_action(screen, search.preview->name, MTG_LIST_TOP,
                       MTG_SLOT_FULL, MTG_ACTION_PRIMARY, choose, 0);
    } else {
        keyboard_search(&search, &matches);
        draw_suggestions(true);
        draw_keys(mtg_action_y(screen, 0));
    }
    const char *undo = review_entry ? "Show results" : search.preview ? "Undo" : "Erase";
    if (cancel_search)
        mtg_footer_action(screen, "Cancel", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, cancel, 0);
    edit_key = mtg_footer_action(screen, undo, cancel_search ? MTG_SLOT_RIGHT : MTG_SLOT_FULL,
                                 MTG_ACTION_PLAIN, NULL, 0);
    if (!review_entry && !search.preview && !*name) {
        update_empty_search();
        // Repeated Erase taps must not activate None when the prefix runs out.
        if (choose_none) mtg_separate_taps(edit_key);
    }
    lv_obj_add_event_cb(edit_key, back, LV_EVENT_CLICKED, NULL);
    lv_obj_update_layout(screen);
}

void keyboard_draw(void)
{
    board_diagnostics_page(DIAG_KEYBOARD);
    draw();
}

void keyboard_refit(void)
{
    if (error_message.label) {
        mtg_label_box_refit(&error_message);
        mtg_refit_actions(screen);
    } else draw();
}

void keyboard_open(lv_obj_t *parent, const char *title, keyboard_pool_t pool,
                   entry_action_t apply, void (*cancel_cb)(void))
{
    keyboard_open_with_none(parent, title, pool, apply, cancel_cb, NULL);
}

void keyboard_open_with_none(lv_obj_t *parent, const char *title, keyboard_pool_t pool,
                             entry_action_t apply, void (*cancel_cb)(void), void (*none)(void))
{
    screen = parent;
    choose_none = none;
    search_title = title;
    search = (keyboard_t){.pool = pool};
    review_entry = NULL;
    apply_entry = apply;
    cancel_search = cancel_cb;
    keyboard_draw();
}
