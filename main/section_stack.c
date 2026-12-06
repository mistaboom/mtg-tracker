#include "section_stack.h"
#include "play_gesture.h"

struct section_navigation {
    lv_event_cb_t expand;
    size_t previous, next;
};

static void bind_section_swipes(lv_obj_t *surface, const struct section_navigation *navigation)
{
    if (!navigation) return;
    if (navigation->previous != SIZE_MAX)
        play_gesture_on(surface, PLAY_INPUT_SWIPE_DOWN, navigation->expand, (intptr_t)navigation->previous);
    if (navigation->next != SIZE_MAX)
        play_gesture_on(surface, PLAY_INPUT_SWIPE_UP, navigation->expand, (intptr_t)navigation->next);
}

static void control(const section_view_t *view, const section_action_t *action, int y)
{
    lv_obj_t *button = mtg_section_button(view->panel, action->counter);
    lv_obj_set_pos(button, view->width - MTG_EDIT_INSET - MTG_EDIT_SIZE, y);
    if (view->expanded) section_flag_attach(button, action);
    play_gesture_on(button, PLAY_INPUT_TAP, action->tap, (intptr_t)view->index);
    bind_section_swipes(button, view->navigation);
}

int section_edit_button(const section_view_t *view, const section_action_t *action)
{
    lv_obj_update_layout(view->panel);
    control(view, action, (lv_obj_get_content_height(view->panel) - MTG_EDIT_SIZE) / 2);
    return view->width - MTG_EDIT_INSET - MTG_EDIT_SIZE - MTG_EDIT_GAP;
}

int section_base_controls(const section_view_t *view, const section_action_t actions[2])
{
    if (!view->expanded) return section_edit_button(view, &actions[0]);
    lv_obj_update_layout(view->panel);
    int step = MTG_EDIT_SIZE + MTG_SPACE_MD;
    int y = (lv_obj_get_content_height(view->panel) - MTG_EDIT_SIZE - step) / 2;
    control(view, &actions[0], y);
    control(view, &actions[1], y + step);
    return view->width - MTG_EDIT_INSET - MTG_EDIT_SIZE - MTG_EDIT_GAP;
}

void section_stack_draw(lv_obj_t *parent, const section_item_t *items, size_t count,
                        size_t active, lv_event_cb_t expand)
{
    size_t visible = 0;
    struct section_navigation navigation = {.expand = expand, .previous = SIZE_MAX, .next = SIZE_MAX};
    for (size_t i = 0; i < count; ++i) {
        if (!items[i].visible) continue;
        if (active >= count || !items[active].visible) active = i;
        if (i < active) navigation.previous = i;
        if (i > active && navigation.next == SIZE_MAX) navigation.next = i;
        ++visible;
    }
    if (!visible) return;
    lv_obj_update_layout(parent);
    int width = lv_obj_get_content_width(parent);
    int height = lv_obj_get_content_height(parent);
    int compact = visible == 1 ? 0 : (height - MTG_SECTION_EXTRA_HEIGHT) / (2 * (int)(visible - 1));
    // With Name hidden, share its space between the remaining two panels.
    if (visible == 2) compact = height * 3 / 10;
    int expanded = height - compact * (int)(visible - 1);
    int y = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!items[i].visible) continue;
        bool selected = i == active;
        int h = selected ? expanded : compact;
        lv_obj_t *panel = lv_obj_create(parent);
        lv_obj_remove_style_all(panel);
        lv_obj_set_scrollable(panel, false);
        lv_obj_set_size(panel, width, h);
        lv_obj_set_y(panel, y);
        mtg_style_section(panel, selected, y != 0);
        int above = y ? MTG_SECTION_PADDING : MTG_SECTION_EDGE;
        int below = y + h == height ? MTG_SECTION_EDGE : MTG_SECTION_PADDING;
        // Center compact text on the pencil while keeping the same fitting
        // height, including when a name and quantity share the row.
        if (!selected) above = below = (above + below) / 2;
        section_view_t view = {
            .panel = panel, .width = width, .expanded = selected, .index = i,
            .navigation = selected ? NULL : &navigation,
            .top = above, .bottom = h - below
        };
        if (!selected) {
            play_gesture_on(panel, PLAY_INPUT_TAP, expand, (intptr_t)i);
            bind_section_swipes(panel, view.navigation);
        }
        items[i].draw(&view);
        y += h;
    }
}
