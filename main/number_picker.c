#include "number_picker.h"
#include "board_diagnostics.h"
#include "play_gesture.h"
#include "ui_theme.h"
#include <inttypes.h>
#include <stdio.h>

typedef struct {
    int32_t minimum, maximum, value;
    number_picker_result_cb_t on_result;
    void *context;
    mtg_label_box_t number;
    lv_obj_t *decrease, *increase;
    bool hold_pending, held, resumed_this_scan;
} number_picker_t;

static number_picker_t *event_picker(lv_event_t *event)
{
    lv_obj_t *button = lv_event_get_current_target(event);
    return lv_obj_get_user_data(lv_obj_get_parent(button));
}

static void refresh(number_picker_t *picker)
{
    char text[sizeof("-2147483648")];
    snprintf(text, sizeof(text), "%" PRId32, picker->value);
    mtg_label_box_set_text(&picker->number, text);
    if (!picker->decrease) return;
    lv_obj_set_state(picker->decrease, LV_STATE_DISABLED, picker->value == picker->minimum);
    lv_obj_set_state(picker->increase, LV_STATE_DISABLED, picker->value == picker->maximum);
}

static void adjust(number_picker_t *picker, int step)
{
    int64_t next = (int64_t)picker->value + step;
    int32_t value = (int32_t)LV_CLAMP(picker->minimum, next, picker->maximum);
    if (value == picker->value) return;
    picker->value = value;
    refresh(picker);
}

static void adjust_surface(lv_obj_t *surface, int step)
{
    adjust(lv_obj_get_user_data(lv_obj_get_parent(surface)), step);
}

static void step_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING && code != LV_EVENT_CLICKED &&
        code != LV_EVENT_LONG_PRESSED && code != LV_EVENT_LONG_PRESSED_REPEAT) return;
    number_picker_t *picker = event_picker(event);
    int step = (intptr_t)lv_event_get_user_data(event);
    if (code == LV_EVENT_PRESSED) {
        picker->held = picker->hold_pending = picker->resumed_this_scan = false;
        return;
    }
    if (code == LV_EVENT_CLICKED) {
        if (picker->held) return;
    } else {
        if (code == LV_EVENT_PRESSING) {
            picker->resumed_this_scan = false;
            if (!picker->hold_pending) return;
        } else if (picker->resumed_this_scan) {
            return; // This pointer scan already fulfilled the overdue step.
        }
        // LVGL may report the hold threshold while the touch driver is
        // bridging a bad packet. A subsequent fresh down can apply it once.
        picker->hold_pending = !play_gesture_sample_confirmed(lv_event_get_indev(event));
        if (picker->hold_pending) return;
        picker->held = true;
        picker->resumed_this_scan = code == LV_EVENT_PRESSING;
        step *= 10;
    }
    adjust(picker, step);
}

static lv_obj_t *step_button(lv_obj_t *page, const char *label, int step, int x, int y, int width)
{
    lv_obj_t *button = mtg_action(page, label, x, y, width, MTG_MIN_TOUCH, MTG_ACTION_PLAIN, NULL, 0);
    // A short release adjusts by one. Holding applies tens and repeats until release.
    lv_obj_add_event_cb(button, step_event, LV_EVENT_ALL, (void *)(intptr_t)step);
    mtg_button_disable(button); // Install the theme's disabled state before refresh.
    return button;
}

static void finish(lv_event_t *event)
{
    number_picker_t *picker = event_picker(event);
    number_picker_result_t result = (number_picker_result_t)(intptr_t)lv_event_get_user_data(event);
    picker->on_result(result, picker->value, picker->context);
}

// The base P/T pair and a single transfer amount use the same fitted title,
// adjustment surface and paired footer. Other pickers use explicit step buttons.
static lv_obj_t *editor_layout(lv_obj_t *page, const char *title, const char *confirm_label,
                               const char *alternate_label, lv_event_cb_t done,
                               mtg_label_box_t *number, number_picker_t *steps)
{
    int width = lv_obj_get_content_width(page);
    int height = lv_obj_get_content_height(page);
    int margin = LV_MIN(width / 12, MTG_SPACE_LG);
    int inner_width = width - 2 * margin;
    int button_width = (inner_width - MTG_SPACE_SM) / 2;
    int right = width - margin - button_width;
    int row_step = MTG_MIN_TOUCH + MTG_SPACE_SM;
    int footer_y = mtg_footer_y(height, MTG_MIN_TOUCH);
    int alternate_y = footer_y - row_step;
    int adjust_y = (alternate_label ? alternate_y : footer_y) - (steps ? row_step : 0);
    int title_height = MTG_FONT_HEADING->line_height;
    int top = MTG_SPACE_MD + (steps ? MTG_MIN_TOUCH : title_height);
    int value_height = adjust_y - top - (steps ? MTG_SPACE_XS : 0);
    int minimum_height = steps ? MTG_FONT_BODY->line_height : 2 * MTG_MIN_TOUCH;
    if (button_width < MTG_MIN_TOUCH || value_height < minimum_height) return NULL;

    mtg_label_box_t heading = mtg_label_box(page, margin, MTG_SPACE_MD, inner_width, title_height, 0);
    mtg_label_box_style(&heading, MTG_SECTION_TITLE, true);
    mtg_label_box_set_text(&heading, title);
    lv_obj_t *surface = page;
    if (steps) {
        steps->decrease = step_button(page, "-", -1, margin, adjust_y, button_width);
        steps->increase = step_button(page, "+",  1, right, adjust_y, button_width);
    } else {
        surface = lv_obj_create(page);
        if (!surface) return NULL;
        lv_obj_remove_style_all(surface);
        lv_obj_set_pos(surface, 0, top);
        lv_obj_set_size(surface, width, value_height);
        top = 0;
    }
    *number = mtg_label_box(surface, margin, top, inner_width, value_height, 0);
    mtg_label_box_style(number, MTG_SECTION_NUMBER, true);

    if (alternate_label)
        mtg_action(page, alternate_label, margin, alternate_y, inner_width, MTG_MIN_TOUCH,
                   MTG_ACTION_PLAIN, done, NUMBER_PICKER_ALTERNATE);
    lv_obj_t *cancel = mtg_action(page, "Cancel", margin, footer_y, button_width, MTG_MIN_TOUCH,
                                  MTG_ACTION_PLAIN, done, NUMBER_PICKER_CANCEL);
    lv_obj_t *accept = mtg_action(page, confirm_label, right, footer_y, button_width, MTG_MIN_TOUCH,
                                  MTG_ACTION_PRIMARY, done, NUMBER_PICKER_CONFIRM);
    mtg_guard_action_pair(cancel, accept);
    return surface;
}

lv_obj_t *number_editor_create(lv_obj_t *parent, const char *title, const char *confirm_label,
                               lv_event_cb_t done, mtg_label_box_t *number)
{
    return editor_layout(parent, title, confirm_label, NULL, done, number, NULL);
}

void number_picker_set_maximum(lv_obj_t *parent, int32_t maximum)
{
    lv_obj_t *page = lv_obj_get_child(parent, 0);
    number_picker_t *picker = page ? lv_obj_get_user_data(page) : NULL;
    if (!picker || maximum < picker->minimum || maximum == picker->maximum) return;
    picker->maximum = maximum;
    picker->value = LV_MIN(picker->value, maximum);
    refresh(picker);
}

bool number_picker_open(lv_obj_t *parent, const number_picker_config_t *config)
{
    if (!parent || !config || !config->title || !config->confirm_label || !config->on_result ||
        config->minimum > config->maximum) return false;
    number_picker_t *picker = lv_malloc(sizeof(*picker));
    if (!picker) return false;
    lv_obj_t *page = lv_obj_create(parent);
    if (!page || !lv_obj_add_event_cb(page, lv_event_free_user_data_cb, LV_EVENT_DELETE, picker)) {
        if (page) lv_obj_delete(page);
        lv_free(picker);
        return false;
    }
    *picker = (number_picker_t){
        .minimum = config->minimum, .maximum = config->maximum,
        .value = LV_CLAMP(config->minimum, config->initial, config->maximum),
        .on_result = config->on_result, .context = config->context
    };
    lv_obj_set_user_data(page, picker);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_set_scrollable(page, false);
    lv_obj_update_layout(page);

    lv_obj_t *surface = editor_layout(page, config->title, config->confirm_label,
                                      config->alternate_label, finish, &picker->number,
                                      config->tap_adjust ? NULL : picker);
    if (!surface || (config->tap_adjust && !play_gesture_attach_count_editor(surface, adjust_surface))) {
        lv_obj_delete(page);
        return false;
    }
    refresh(picker);

    // LVGL has copied the captions. The old view can now release its text and state.
    while (lv_obj_get_child(parent, 0) != page)
        lv_obj_delete(lv_obj_get_child(parent, 0));
    lv_obj_update_layout(page);
    board_diagnostics_page(DIAG_NUMBER);
    return true;
}
