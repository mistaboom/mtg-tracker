#include "number_picker.h"
#include "board_diagnostics.h"
#include "play_gesture.h"
#include "ui_theme.h"
#include <inttypes.h>
#include <stdio.h>

typedef struct {
    int32_t minimum, maximum, value, saved;
    bool edit_marker, marker_is_counter, reclassify;
    number_picker_result_cb_t on_result;
    void *context;
    number_editor_t editor;
    mtg_label_box_t hint;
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
    mtg_label_box_set_text(&picker->editor.number, text);
    if (!picker->edit_marker) return;

    bool remove = !picker->value;
    number_editor_t *editor = &picker->editor;
    bool counter = picker->marker_is_counter != picker->reclassify;
    if (editor->alternate) {
        mtg_action_set_text(editor->alternate, counter ? "Make ability" : "Make counter");
        lv_obj_set_state(editor->alternate, LV_STATE_DISABLED, remove);
    }
    mtg_label_box_set_text(&picker->hint, remove ? "Remove this entry?" :
                           picker->value == picker->maximum ? "Limit reached" :
                           counter ? "Counter" : "Base ability");
    mtg_action_set_text(editor->confirm, remove ? "Remove" : "Save");
    mtg_edit_actions_update(editor->leave, editor->confirm, picker->value != picker->saved || picker->reclassify);
    // A stored numbered ability can itself have value zero. Removing it
    // still changes the record, even when there is no draft to discard.
    if (remove) lv_obj_remove_state(editor->confirm, LV_STATE_DISABLED);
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

static void finish(lv_event_t *event)
{
    number_picker_t *picker = event_picker(event);
    number_picker_result_t result = (number_picker_result_t)(intptr_t)lv_event_get_user_data(event);
    if (picker->edit_marker && result == NUMBER_PICKER_ALTERNATE) {
        picker->reclassify = !picker->reclassify;
        refresh(picker);
        return;
    }
    if (result == NUMBER_PICKER_CONFIRM && picker->reclassify && picker->value)
        result = NUMBER_PICKER_RECLASSIFY;
    picker->on_result(result, picker->value, picker->context);
}

// All numeric editors use the same upper/lower adjustment surface.
static lv_obj_t *editor_layout(lv_obj_t *page, const char *title, const char *confirm_label,
                               const char *alternate_label, lv_event_cb_t done, number_editor_t *editor)
{
    int width = lv_obj_get_content_width(page);
    int margin = mtg_action_inset(width);
    int inner_width = width - 2 * margin;
    int bottom = mtg_action_y(page, alternate_label ? 1 : 0);
    int height = bottom - MTG_PAGE_TITLE_BOTTOM;
    if (inner_width < 2 * MTG_MIN_TOUCH + MTG_ACTION_GAP || height < 2 * MTG_MIN_TOUCH) return NULL;

    // Keep the visual layout between the title and actions. The gesture
    // surface spans the page so its midpoint never depends on the buttons.
    lv_obj_t *surface = lv_obj_create(page);
    if (!surface) return NULL;
    lv_obj_remove_style_all(surface);
    lv_obj_set_size(surface, lv_pct(100), lv_pct(100));
    editor->title = mtg_page_title(page, title);
    editor->number = mtg_role_box(surface, "", margin, MTG_PAGE_TITLE_BOTTOM, inner_width, height,
                                  MTG_SECTION_NUMBER, true);

    editor->alternate = alternate_label
        ? mtg_row_action(page, alternate_label, bottom, MTG_SLOT_FULL,
                         MTG_ACTION_PLAIN, done, NUMBER_PICKER_ALTERNATE)
        : NULL;
    editor->leave = mtg_footer_action(page, "Cancel", MTG_SLOT_LEFT, MTG_ACTION_PLAIN,
                                      done, NUMBER_PICKER_CANCEL);
    editor->confirm = mtg_footer_action(page, confirm_label, MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY,
                                        done, NUMBER_PICKER_CONFIRM);
    mtg_action_press_on_face(editor->leave);
    mtg_action_press_on_face(editor->confirm);
    if (editor->alternate) mtg_action_press_on_face(editor->alternate);
    return surface;
}

lv_obj_t *number_editor_create(lv_obj_t *parent, const char *title, const char *confirm_label,
                               lv_event_cb_t done, number_editor_t *editor)
{
    return editor_layout(parent, title, confirm_label, NULL, done, editor);
}

void number_editor_refit(const number_editor_t *editor)
{
    mtg_label_box_refit(&editor->title);
    mtg_label_box_refit(&editor->number);
    mtg_refit_actions(lv_obj_get_parent(editor->title.label));
}

void number_picker_refit(lv_obj_t *parent)
{
    number_picker_t *picker = lv_obj_get_user_data(lv_obj_get_child(parent, 0));
    number_editor_refit(&picker->editor);
    if (picker->edit_marker)
        mtg_label_box_refit(&picker->hint);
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

void number_picker_rebase_marker(lv_obj_t *parent, int32_t maximum, int32_t saved)
{
    number_picker_t *picker = lv_obj_get_user_data(lv_obj_get_child(parent, 0));
    if (maximum == picker->maximum && saved == picker->saved) return;
    int64_t next = (int64_t)picker->value + saved - picker->saved;
    picker->saved = saved;
    picker->maximum = maximum;
    picker->value = (int32_t)LV_CLAMP(picker->minimum, next, maximum);
    refresh(picker);
}

bool number_picker_open(lv_obj_t *parent, const number_picker_config_t *config)
{
    if (!parent || !config || !config->title || !config->on_result || config->minimum > config->maximum)
        return false;
    const char *confirm = config->edit_marker ? "Save" : config->confirm_label;
    if (!confirm) return false;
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
        .edit_marker = config->edit_marker, .marker_is_counter = config->marker_is_counter,
        .on_result = config->on_result, .context = config->context
    };
    lv_obj_set_user_data(page, picker);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_set_scrollable(page, false);
    lv_obj_update_layout(page);

    lv_obj_t *surface = editor_layout(page, config->title, confirm,
                                      config->can_reclassify ? "Make counter" : config->alternate_label,
                                      finish, &picker->editor);
    if (!surface || !play_gesture_attach_count_editor(surface, adjust_surface)) {
        lv_obj_delete(page);
        return false;
    }
    if (config->edit_marker) {
        picker->saved = picker->value;
        // Keep the value centered in the available space when showing a hint.
        int height = picker->editor.number.height;
        int inset = LV_MIN(MTG_CAPTION_HEIGHT, height / 4);
        picker->editor.number.top += inset;
        picker->editor.number.height -= 2 * inset;
        lv_obj_update_layout(page);
        int hint_top = picker->editor.number.top + picker->editor.number.height;
        picker->hint = mtg_page_caption(surface, hint_top, inset, MTG_CAPTION, "");
    }
    refresh(picker);

    // LVGL has copied the captions. The old view can now release its text and state.
    while (lv_obj_get_child(parent, 0) != page)
        lv_obj_delete(lv_obj_get_child(parent, 0));
    lv_obj_update_layout(page);
    board_diagnostics_page(DIAG_NUMBER);
    return true;
}
