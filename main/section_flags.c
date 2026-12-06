#include "section_stack.h"
#include "play_gesture.h"

enum { OPEN_MS = 200, LINGER_MS = 1000, CLOSE_MS = 150, HIDE_TRAVEL = 144 };

// The tracker has one pointer. A second preview replaces any lingering one.
static struct {
    lv_obj_t *button, *pill, *target;
    const section_action_t *action;
    lv_point_t start, destination;
    int home, size, length, extension, drag;
    bool held, opened;
} flag;

static void extend(void *pill, int32_t pixels)
{
    if (pill != flag.pill) return;
    flag.extension = pixels;
    lv_obj_set_x(pill, flag.home - pixels);
    lv_obj_set_width(pill, flag.size + pixels);
    if (flag.target) {
        int drag = LV_MIN(flag.drag, pixels);
        lv_obj_set_x(flag.button, flag.home - drag);
        lv_obj_set_style_opa(flag.target, LV_OPA_40 + (LV_OPA_COVER - LV_OPA_40) * drag / flag.length, 0);
    }
}

void section_flag_close(void)
{
    if (!flag.pill) return;
    if (flag.action->highlight) flag.action->highlight(-1);
    if (flag.target) lv_obj_set_x(flag.button, flag.home);
    lv_obj_t *pill = flag.pill;
    flag.pill = NULL;
    lv_obj_delete(pill);
}

static void retract(uint32_t delay);

static void finished(lv_anim_t *animation)
{
    if (animation->var != flag.pill) return;
    if (!flag.extension) {
        section_flag_close();
        return;
    }
    flag.opened = true;
    if (!flag.held) retract(LINGER_MS);
}

static void animate(int end, uint32_t duration, uint32_t delay)
{
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, flag.pill);
    lv_anim_set_exec_cb(&animation, extend);
    lv_anim_set_values(&animation, flag.extension, end);
    lv_anim_set_duration(&animation, duration);
    lv_anim_set_delay(&animation, delay);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&animation, finished);
    if (!lv_anim_start(&animation)) section_flag_close();
}

static void retract(uint32_t delay)
{
    if (flag.extension) animate(0, CLOSE_MS, delay);
    else section_flag_close();
}

// A fresh tap on a visible extension edits the same thing as its icon.
// Holding it instead keeps the preview open, without touching covered rows.
static void hold_detail(lv_obj_t *pill, play_hold_phase_t phase, lv_point_t point)
{
    (void)point;
    if (pill != flag.pill) return;
    if (phase == PLAY_HOLD_START) {
        flag.held = true;
        if (flag.opened) animate(flag.length, OPEN_MS, 0);
    } else if (phase == PLAY_HOLD_END || phase == PLAY_HOLD_CANCEL) {
        flag.held = false;
        if (flag.opened) retract(LINGER_MS);
    }
}

static void reveal(lv_obj_t *button, lv_point_t point)
{
    section_flag_close();
    const section_action_t *action = lv_obj_get_user_data(button);
    // A tap-only pencil still consumes a hold so release cannot open Rename.
    if (!action->hide && !action->value && !action->highlight) return;
    lv_obj_update_layout(button);
    flag.button = button;
    flag.action = action;
    flag.home = lv_obj_get_x(button);
    flag.size = lv_obj_get_width(button);
    flag.start = point;
    flag.target = NULL;
    flag.drag = flag.extension = 0;
    flag.held = true;
    flag.opened = false;
    if (flag.action->hide) {
        lv_area_t bounds;
        lv_obj_get_coords(button, &bounds);
        int travel = LV_MIN(HIDE_TRAVEL, flag.home - MTG_SECTION_EDGE);
        flag.destination = (lv_point_t){bounds.x1 + flag.size / 2 - travel, bounds.y1 + flag.size / 2};
        flag.pill = mtg_hide_track(button, travel, &flag.target);
    } else {
        char value[32] = "";
        if (flag.action->value) flag.action->value(flag.action->counter, value, sizeof(value));
        flag.pill = mtg_detail_flag(button, flag.action->counter, value[0] ? value : NULL);
    }
    if (!flag.pill) return;
    if (!flag.target) {
        play_gesture_attach_hold(flag.pill, hold_detail);
        play_gesture_on(flag.pill, PLAY_INPUT_TAP, flag.action->tap, 0);
    }
    lv_obj_update_layout(flag.pill);
    flag.length = lv_obj_get_width(flag.pill) - flag.size;
    if (flag.action->highlight) flag.action->highlight(flag.action->counter);
    animate(flag.length, OPEN_MS, 0);
}

static void preview(lv_obj_t *button, play_hold_phase_t phase, lv_point_t point)
{
    if (phase == PLAY_HOLD_START) {
        reveal(button, point);
        return;
    }
    if (!flag.pill || flag.button != button) return;
    if (phase == PLAY_HOLD_CANCEL) {
        section_flag_close();
        return;
    }
    if (flag.target) {
        flag.drag = LV_CLAMP(0, flag.start.x - point.x, flag.length);
        extend(flag.pill, flag.extension);
    }
    if (phase != PLAY_HOLD_END) return;
    flag.held = false;
    if (flag.target) {
        int dx = point.x - flag.destination.x, dy = point.y - flag.destination.y;
        int radius = flag.size / 2;
        if (flag.extension >= flag.length - radius && dx * dx + dy * dy <= radius * radius) {
            void (*hide)(void) = flag.action->hide;
            section_flag_close();
            hide();
        } else retract(0);
    } else if (flag.opened) retract(LINGER_MS);
}

// A panel rebuild deletes the overlay and its LVGL animation with the panel.
// Forget the preview before child deletion can invalidate highlighted rows.
static void forget_panel(lv_event_t *event)
{
    if (flag.pill && lv_obj_get_parent(flag.pill) == lv_event_get_target(event)) flag.pill = NULL;
}

void section_flag_attach(lv_obj_t *button, const section_action_t *action)
{
    lv_obj_set_user_data(button, (void *)action);
    if (!action->counter)
        lv_obj_add_event_cb(lv_obj_get_parent(button), forget_panel, LV_EVENT_DELETE, NULL);
    play_gesture_attach_hold(button, preview);
}
