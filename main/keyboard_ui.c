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
static matches_t matches;
static lv_obj_t *suggestions[MATCH_PAGE];

static int keyboard_footer_y(void)
{
    return mtg_footer_y(lv_display_get_vertical_resolution(lv_obj_get_display(screen)), MTG_MIN_TOUCH);
}

static void cancel(lv_event_t *e) { (void)e; cancel_search(); }

static void back(lv_event_t *e)
{
    (void)e;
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
    mtg_title(screen, message, MTG_FONT_BODY, 40, 180, MTG_COUNT_WIDTH);
    mtg_action(screen, "Back", 132, keyboard_footer_y(), 216, MTG_MIN_TOUCH,
               MTG_ACTION_ACCENT_TEXT, return_to_search, 0);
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
    if (actions & search.pool.preferred_action) actions = search.pool.preferred_action;
    select_option(entry, actions);
}

static void draw_suggestions(void)
{
    int width = matches.total > MATCH_PAGE ? 292 : MTG_COUNT_WIDTH;
    for (size_t i = 0; i < MATCH_PAGE; ++i) {
        suggestions[i] = matches.page[i]
            ? mtg_action(screen, matches.page[i]->name, 40, 67 + 51 * i, width, 48,
                         MTG_ACTION_ACCENT_TEXT, choose, i)
            : NULL;
    }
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
    draw_suggestions();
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
    keyboard_key_grid(screen, MTG_KEY_TOP, footer_y - MTG_SPACE_SM, visible, 4, key_click);
}

void keyboard_key_grid(lv_obj_t *parent, int top, int bottom, const char *const rows[],
                       size_t count, lv_event_cb_t click)
{
    int active = 0;
    for (size_t r = 0; r < count; ++r)
        if (*rows[r]) ++active;
    const int width = MTG_SCREEN_SIZE - 2 * MTG_KEY_MARGIN;
    const int space = bottom - top - (active - 1) * MTG_KEY_GAP;
    lv_obj_t *letters[52];
    size_t letter_count = 0;
    int row = 0;
    for (size_t r = 0; r < count; ++r) {
        int keys = strlen(rows[r]);
        if (!keys) continue;
        int offset = space * row / active;
        int y = top + offset + row * MTG_KEY_GAP;
        int h = space * ++row / active - offset;
        for (int j = 0; j < keys; ++j) {
            char c = rows[r][j], label[2] = {c, 0};
            int left = width * j / keys, right = width * (j + 1) / keys;
            lv_obj_t *key = mtg_action(parent, c == ' ' ? "Space" : label, MTG_KEY_MARGIN + left,
                                       y, right - left - MTG_KEY_GAP, h, MTG_ACTION_PLAIN, click, c);
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) letters[letter_count++] = key;
        }
    }
    mtg_style_keyboard_letters(letters, letter_count);
}

static void action_row(const char *title, unsigned flag, int *y)
{
    mtg_action(screen, title, 64, *y, 352, MTG_ROW_HEIGHT, MTG_ACTION_ACCENT_TEXT, apply, flag);
    *y += MTG_ROW_HEIGHT + MTG_KEY_GAP;
}

void keyboard_draw(void)
{
    board_diagnostics_page(DIAG_KEYBOARD);
    lv_obj_clean(screen);
    const char *name = search.typed;
    const char *title = review_entry ? review_entry->name : *name ? name : search_title;
    const int footer_y = keyboard_footer_y();
    // “Add ability” starts one pixel inside the heading label.
    mtg_title(screen, title, MTG_FONT_HEADING, 60, MTG_FOOTER_INSET - 1, 360);
    if (review_entry) {
        int y = 94;
        if (review_actions & VOC_CREATURE) action_row("Creature", VOC_CREATURE, &y);
        if (review_actions & VOC_QUANTITY) action_row("Noncreature", VOC_QUANTITY, &y);
        if (review_actions & VOC_ABILITY) action_row("Add ability", VOC_ABILITY, &y);
        if (review_actions & VOC_COUNTER) action_row("Add counter", VOC_COUNTER, &y);
    } else if (search.preview) {
        mtg_action(screen, search.preview->name, 40, 94, MTG_COUNT_WIDTH, MTG_ROW_HEIGHT,
                   MTG_ACTION_PRIMARY, choose, 0);
    } else {
        keyboard_search(&search, &matches);
        draw_suggestions();
        if (matches.total > MATCH_PAGE)
            mtg_action(screen, "More", 340, 84, 100, MTG_MIN_TOUCH, MTG_ACTION_PLAIN, next_page, 0);
        draw_keys(footer_y);
    }
    const char *undo = review_entry ? "Back" : search.preview ? "Undo" : "Erase";
    if (cancel_search) {
        mtg_action(screen, "Cancel", MTG_SPACE_LG, footer_y, MTG_PAIR_WIDTH,
                   MTG_MIN_TOUCH, MTG_ACTION_PLAIN, cancel, 0);
        mtg_action(screen, undo, MTG_SPACE_LG + MTG_PAIR_WIDTH + MTG_SPACE_SM, footer_y,
                   MTG_PAIR_WIDTH, MTG_MIN_TOUCH, MTG_ACTION_PLAIN, back, 0);
    } else {
        mtg_action(screen, undo, (MTG_SCREEN_SIZE - MTG_PAIR_WIDTH) / 2, footer_y,
                   MTG_PAIR_WIDTH, MTG_MIN_TOUCH, MTG_ACTION_PLAIN, back, 0);
    }
    lv_obj_update_layout(screen);
}

void keyboard_open(lv_obj_t *parent, const char *title, keyboard_pool_t pool,
                   entry_action_t apply, void (*cancel_cb)(void))
{
    screen = parent;
    search_title = title;
    search = (keyboard_t){.pool = pool};
    review_entry = NULL;
    apply_entry = apply;
    cancel_search = cancel_cb;
    keyboard_draw();
}
