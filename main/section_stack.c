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

int section_edit_button(const section_view_t *view, lv_event_cb_t on_edit)
{
    lv_obj_update_layout(view->panel);
    int x = view->width - MTG_EDIT_INSET - MTG_EDIT_SIZE;
    int y = (lv_obj_get_content_height(view->panel) - MTG_EDIT_SIZE) / 2;
    lv_obj_t *button = mtg_edit_button_create(view->panel);
    lv_obj_set_pos(button, x, y);
    play_gesture_on(button, PLAY_INPUT_TAP, on_edit, (intptr_t)view->index);
    bind_section_swipes(button, view->navigation);
    return x - MTG_EDIT_GAP;
}

int section_base_controls(const section_view_t *view, lv_event_cb_t base, lv_event_cb_t counter,
                          mtg_label_box_t *values)
{
    if (!view->expanded) return section_edit_button(view, base);

    int width = MTG_EDIT_SIZE + 2 * MTG_SPACE_SM;
    // Leave room for the bottom value at the rounded corner of the display.
    int inset = values ? MTG_EDIT_SIZE / 2 : MTG_EDIT_INSET;
    int x = view->width - inset - width;
    int caption_y = MTG_EDIT_SIZE + MTG_SPACE_XS / 2;
    int caption_h = mtg_font_face(mtg_font_current(), MTG_TEXT_SMALL)->line_height;
    int value_y = caption_y + caption_h;
    int value_h = values ? MTG_FONT_BODY->line_height : 0;
    int height = value_y + value_h;
    int gap = values ? MTG_SPACE_XS : MTG_SPACE_MD;
    int y = view->top + (view->bottom - view->top - 2 * height - gap) / 2;
    for (unsigned i = 0; i < 2; ++i) {
        // Tapping a caption or its value must open the same editor as the
        // icon, without adjusting the underlying stats or adding a counter.
        lv_event_cb_t action = i ? counter : base;
        lv_obj_t *group = lv_obj_create(view->panel);
        lv_obj_remove_style_all(group);
        lv_obj_set_size(group, width, height);
        lv_obj_set_pos(group, x, y);
        play_gesture_on(group, PLAY_INPUT_TAP, action, (intptr_t)view->index);
        lv_obj_t *button = i ? mtg_add_button_create(group) : mtg_edit_button_create(group);
        lv_obj_set_pos(button, (width - MTG_EDIT_SIZE) / 2, 0);
        play_gesture_on(button, PLAY_INPUT_TAP, action, (intptr_t)view->index);

        const char *caption = i ? (values ? "Counters" : "Counter") : "Base";
        mtg_role_box(group, caption, 0, caption_y, width, caption_h, MTG_NOTE, false);
        if (values)
            values[i] = mtg_label_box(group, 0, value_y, width, value_h, MTG_STAT_DETAIL, true);
        y += height + gap;
    }
    return x - MTG_EDIT_GAP;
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
        section_view_t view = {
            .panel = panel, .width = width, .expanded = selected, .index = i,
            .navigation = selected ? NULL : &navigation,
            .top = y ? MTG_SECTION_PADDING : MTG_SECTION_EDGE,
            .bottom = h - (y + h == height ? MTG_SECTION_EDGE : MTG_SECTION_PADDING)
        };
        if (!selected) {
            play_gesture_on(panel, PLAY_INPUT_TAP, expand, (intptr_t)i);
            bind_section_swipes(panel, view.navigation);
        }
        items[i].draw(&view);
        y += h;
    }
}
