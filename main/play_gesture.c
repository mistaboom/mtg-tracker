#include "play_gesture.h"
#include <stdlib.h>

enum {
    SWIPE_PX = 28,
    TAP_SLOP_PX = 12,
    PREVIEW_MS = 250,
    HOLD_MS = 600,
    REPEAT_MS = 500,
    HOLD_STEP = 10,
    FLICK_WINDOW_MS = 100,
};

typedef struct {
    play_gesture_mode_t mode;
    int split_x;
    play_gesture_cb_t dispatch;
    play_count_editor_cb_t editor;
    play_hold_cb_t hold;
} gesture_binding_t;

typedef enum { TAP, PREVIEW, WAITING_FOR_SWIPE, VERTICAL_SWIPE, HORIZONTAL_SWIPE, IGNORED } contact_phase_t;

// The board has a single pointer. The original section owns a touch unless
// the user finishes a swipe inside an explicit destination.
static struct {
    lv_obj_t *surface;
    lv_indev_t *finger;
    lv_point_t start;
    lv_point_t midpoint;
    const gesture_binding_t *binding;
    play_hold_cb_t hold;
    contact_phase_t phase;
    play_gesture_action_t action;
    int sign;
    uint32_t armed_at;
    uint32_t moved_at, sampled_at;
    int32_t last_x, velocity;
    bool was_scrollable, chained_x, chained_y;
    bool repeated;
} contact;

// LVGL can report gestures during a press and a click after its release.
// Let through only the input the tracker recognized for that contact.
static play_navigation_cb_t navigation;
static lv_obj_t *swipe_target;
static void (*swipe_action)(void);
static lv_indev_t *unconfirmed_pointer;
static lv_obj_t *accepted_surface;
static lv_event_code_t accepted_event;
static bool accepted_hold;
static const lv_event_code_t input_events[] = {
    [PLAY_INPUT_TAP] = LV_EVENT_CLICKED,
    [PLAY_INPUT_SWIPE_UP] = LV_EVENT_GESTURE_UP,
    [PLAY_INPUT_SWIPE_DOWN] = LV_EVENT_GESTURE_DOWN,
};

static void end_contact(void)
{
    if (contact.finger && contact.phase == HORIZONTAL_SWIPE) {
        lv_obj_set_scrollable(contact.surface, contact.was_scrollable);
        lv_obj_set_scroll_chain_hor(contact.surface, contact.chained_x);
        lv_obj_set_scroll_chain_ver(contact.surface, contact.chained_y);
    }
    contact.surface = NULL;
    contact.finger = NULL;
    contact.binding = NULL;
    contact.hold = NULL;
}

static void cancel_contact(void)
{
    lv_obj_t *screen = contact.finger && contact.phase == HORIZONTAL_SWIPE
                       ? lv_obj_get_screen(contact.surface) : NULL;
    if (contact.hold && contact.phase == PREVIEW)
        contact.hold(contact.surface, PLAY_HOLD_CANCEL, contact.start);
    accepted_surface = NULL;
    end_contact();
    if (screen && navigation) navigation(screen, PLAY_NAV_CANCEL, 0, 0);
}

void play_gesture_cancel(void)
{
    if (contact.finger && lv_indev_get_state(contact.finger) == LV_INDEV_STATE_PRESSED)
        lv_indev_wait_release(contact.finger);
    cancel_contact();
}

void play_gesture_set_sample_confirmed(lv_indev_t *finger, bool confirmed)
{
    if (!confirmed) unconfirmed_pointer = finger;
    else if (unconfirmed_pointer == finger) unconfirmed_pointer = NULL;
}

bool play_gesture_sample_confirmed(lv_indev_t *finger)
{
    return !finger || finger != unconfirmed_pointer;
}

static void adjust(const gesture_binding_t *binding, lv_obj_t *surface,
                   play_gesture_action_t action, int delta)
{
    if (binding->editor) binding->editor(surface, delta);
    else binding->dispatch(action, delta);
}

static void repeat_if_held(void)
{
    if (!contact.binding || !play_gesture_sample_confirmed(contact.finger) ||
        (contact.phase != TAP && contact.phase != VERTICAL_SWIPE)) return;
    uint32_t delay = contact.repeated ? REPEAT_MS : HOLD_MS;
    if (lv_tick_elaps(contact.armed_at) < delay) return;
    if (lv_obj_get_screen(contact.surface) != lv_display_get_screen_active(lv_obj_get_display(contact.surface))) {
        end_contact();
        return;
    }
    // Repeats follow pointer scans, so a timer cannot edit before the touch
    // driver has had a chance to confirm this sample or report a lost finger.
    contact.repeated = true;
    contact.armed_at += delay;
    // Preserve cadence across ordinary scan jitter. After a long stall, skip
    // missed repeats instead of issuing a burst when the UI resumes.
    if (lv_tick_elaps(contact.armed_at) >= REPEAT_MS) contact.armed_at = lv_tick_get();
    adjust(contact.binding, contact.surface, contact.action, contact.sign * HOLD_STEP);
}

static void arm_adjust(contact_phase_t phase, play_gesture_action_t action, int sign)
{
    contact.phase = phase;
    contact.action = action;
    contact.sign = sign;
    contact.armed_at = lv_tick_get();
    contact.repeated = false;
}

static void begin_contact(lv_obj_t *surface, const gesture_binding_t *binding,
                          lv_indev_t *finger, lv_point_t point)
{
    accepted_surface = NULL;
    contact.surface = surface;
    contact.hold = binding ? binding->hold : NULL;
    contact.binding = contact.hold ? NULL : binding;
    contact.finger = finger;
    contact.start = point;
    contact.last_x = point.x;
    contact.sampled_at = contact.moved_at = lv_tick_get();
    contact.velocity = 0;
    contact.repeated = false;
    if (!contact.binding) {
        contact.phase = TAP;
        contact.armed_at = lv_tick_get();
        return;
    }
    lv_area_t bounds;
    lv_obj_get_coords(surface, &bounds);
    contact.midpoint.x = bounds.x1 + (binding->split_x ? binding->split_x : lv_area_get_width(&bounds) / 2);
    contact.midpoint.y = bounds.y1 + lv_area_get_height(&bounds) / 2;
    arm_adjust(TAP, binding->mode == PLAY_GESTURE_COUNT ? PLAY_ADJUST_COUNT : PLAY_ADJUST_PAIR,
               point.y < contact.midpoint.y ? 1 : -1);
}

static void track_motion(lv_point_t point)
{
    int dx = point.x - contact.start.x;
    int distance_x = abs(dx);
    int dy = point.y - contact.start.y;
    int distance_y = abs(dy);
    uint32_t elapsed = LV_MAX(1u, lv_tick_elaps(contact.sampled_at));
    contact.sampled_at = lv_tick_get();
    if (point.x != contact.last_x) {
        contact.velocity = (point.x - contact.last_x) * 1000 / (int32_t)elapsed;
        contact.last_x = point.x;
        contact.moved_at = contact.sampled_at;
    }
    if (contact.phase == HORIZONTAL_SWIPE) {
        if (navigation) navigation(lv_obj_get_screen(contact.surface), PLAY_NAV_DRAG, dx, 0);
        return;
    }
    // Passive controls tolerate a little drift. Numeric panels also cancel a
    // pending hold on smaller motion.
    int motion_threshold = (contact.binding || contact.hold) ? TAP_SLOP_PX + 1 : SWIPE_PX;
    if (contact.phase == TAP && (distance_x >= motion_threshold || distance_y >= motion_threshold)) {
        contact.phase = contact.repeated ? IGNORED : WAITING_FOR_SWIPE;
    }
    if (contact.phase != WAITING_FOR_SWIPE) return;
    if (lv_indev_get_scroll_obj(contact.finger)) {
        // The native vertical list can claim a contact before the swipe threshold.
        contact.phase = IGNORED;
    } else if (distance_x >= SWIPE_PX && distance_x >= distance_y) {
        if (contact.binding && (contact.binding->mode == PLAY_GESTURE_STAT_EDITOR || contact.binding->editor)) {
            contact.phase = IGNORED;
            return;
        }
        contact.phase = HORIZONTAL_SWIPE;
        // Prevent the native list from claiming this drag if the finger turns
        // downward later. Restore the original flags before the next contact.
        contact.was_scrollable = lv_obj_is_scrollable(contact.surface);
        contact.chained_x = lv_obj_is_scroll_chain_hor(contact.surface);
        contact.chained_y = lv_obj_is_scroll_chain_ver(contact.surface);
        lv_obj_set_scrollable(contact.surface, false);
        lv_obj_set_scroll_chain(contact.surface, false);
        if (navigation) navigation(lv_obj_get_screen(contact.surface), PLAY_NAV_DRAG, dx, 0);
    } else if (distance_y >= SWIPE_PX && distance_y > distance_x) {
        int sign = dy < 0 ? 1 : -1;
        if (contact.binding && contact.binding->mode == PLAY_GESTURE_COUNT) {
            contact.phase = IGNORED;
        } else if (contact.binding) {
            arm_adjust(VERTICAL_SWIPE, contact.start.x < contact.midpoint.x ? PLAY_ADJUST_POWER : PLAY_ADJUST_TOUGHNESS,
                       sign);
        } else {
            contact.phase = VERTICAL_SWIPE;
            contact.sign = sign;
        }
    }
}

void play_gesture_swipe_up_into(lv_obj_t *panel, void (*action)(void))
{
    swipe_target = panel;
    swipe_action = action;
    lv_obj_null_on_delete(&swipe_target);
}

static bool over_swipe_target(lv_point_t point)
{
    // Once a hold has changed a number it owns the rest of this touch.
    if (!swipe_target || contact.phase != VERTICAL_SWIPE || contact.sign < 0 || contact.repeated ||
        lv_obj_get_screen(contact.surface) != lv_obj_get_screen(swipe_target)) return false;
    lv_area_t bounds;
    lv_obj_get_coords(swipe_target, &bounds);
    return contact.start.y > bounds.y2 && point.y >= bounds.y1 && point.y <= bounds.y2 &&
           point.x >= bounds.x1 && point.x <= bounds.x2;
}

static void release_contact(bool on_target)
{
    lv_obj_t *surface = contact.surface;
    lv_indev_t *finger = contact.finger;
    if (lv_indev_get_scroll_obj(finger)) {
        // A vertical list scroll owns this contact even if it later turns sideways.
        cancel_contact();
        return;
    }
    if (on_target) {
        end_contact();
        lv_indev_reset(finger, surface);
        swipe_action();
        return;
    }
    if (contact.phase == HORIZONTAL_SWIPE) {
        lv_obj_t *screen = lv_obj_get_screen(surface);
        int32_t dx = contact.last_x - contact.start.x;
        int32_t velocity = lv_tick_elaps(contact.moved_at) <= FLICK_WINDOW_MS ? contact.velocity : 0;
        end_contact();
        // Consume the release click, including on native marker-row buttons.
        lv_indev_reset(finger, surface);
        if (navigation) navigation(screen, PLAY_NAV_RELEASE, dx, velocity);
        return;
    }
    if (!contact.binding) {
        bool swiped = contact.phase == VERTICAL_SWIPE;
        if (swiped || contact.phase == TAP) {
            accepted_surface = surface;
            accepted_hold = !swiped && lv_tick_elaps(contact.armed_at) >= HOLD_MS;
            accepted_event = swiped ? (contact.sign > 0 ? LV_EVENT_GESTURE_UP : LV_EVENT_GESTURE_DOWN)
                                    : LV_EVENT_CLICKED;
        }
        end_contact();
        if (swiped) lv_obj_send_event(surface, accepted_event, finger);
        return;
    }
    // Release can cross the hold threshold between ordinary pointer scans.
    // Time bridged by a stale sample cannot promote a short tap to a hold.
    bool apply = (contact.phase == TAP || contact.phase == VERTICAL_SWIPE) && !contact.repeated;
    bool held = play_gesture_sample_confirmed(finger) && lv_tick_elaps(contact.armed_at) >= HOLD_MS;
    int delta = contact.sign * (held ? HOLD_STEP : 1);
    const gesture_binding_t *binding = contact.binding;
    play_gesture_action_t action = contact.action;
    end_contact();
    if (apply) adjust(binding, surface, action, delta);
}

static void handle_pointer(lv_event_t *event)
{
    lv_obj_t *surface = lv_event_get_current_target(event);
    gesture_binding_t *binding = lv_event_get_user_data(event);
    lv_event_code_t code = lv_event_get_code(event);
    if (lv_event_get_target(event) != surface) return;
    if (code == LV_EVENT_DELETE) {
        if (surface == accepted_surface) accepted_surface = NULL;
        if (surface == contact.surface) play_gesture_cancel();
        lv_free(binding);
        return;
    }
    // A reset ends LVGL's ownership without sending RELEASED or PRESS_LOST.
    // The old hold and a partially moved page must end at the same time.
    if (code == LV_EVENT_INDEV_RESET) {
        if (surface == contact.surface && lv_event_get_param(event) == contact.finger) cancel_contact();
        return;
    }
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING &&
        code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST) return;

    lv_indev_t *finger = lv_event_get_indev(event);
    if (!finger || lv_indev_get_type(finger) != LV_INDEV_TYPE_POINTER) return;
    lv_point_t point;
    lv_indev_get_point(finger, &point);
    if (code == LV_EVENT_PRESSED) {
        if (contact.finger && contact.finger != finger) return;
        // A disabled control can miss its release. This fresh press from the
        // same pointer supersedes it even when it starts on another widget.
        if (contact.finger) cancel_contact();
        begin_contact(surface, binding, finger, point);
    } else if (finger == contact.finger && surface == contact.surface) {
        if (code == LV_EVENT_PRESS_LOST) {
            cancel_contact();
        } else if (contact.hold && (contact.phase == PREVIEW ||
                   (contact.phase == TAP && lv_tick_elaps(contact.armed_at) >= PREVIEW_MS))) {
            // Check on release too, in case it is the first scan past the
            // threshold. Never turn a lingering press into an editor click.
            if (!play_gesture_sample_confirmed(finger)) {
                if (code == LV_EVENT_RELEASED) cancel_contact();
                return;
            }
            if (contact.phase == TAP) {
                contact.phase = PREVIEW;
                contact.hold(surface, PLAY_HOLD_START, contact.start);
            }
            if (code == LV_EVENT_RELEASED) {
                play_hold_cb_t hold = contact.hold;
                end_contact();
                hold(surface, PLAY_HOLD_END, point);
            } else contact.hold(surface, PLAY_HOLD_MOVE, point);
        } else {
            track_motion(point);
            bool on_target = over_swipe_target(point);
            if (code == LV_EVENT_RELEASED) release_contact(on_target);
            // Pausing over the destination must not repeat a stat change.
            // Sliding back out still allows a normal swipe or a fresh hold.
            else if (on_target) contact.armed_at = lv_tick_get();
            else repeat_if_held();
        }
    }
}

static void make_surface(lv_obj_t *surface)
{
    lv_obj_set_clickable(surface, true);
    lv_obj_set_press_lock(surface, true);
}

static bool attach(lv_obj_t *surface, gesture_binding_t config)
{
    gesture_binding_t *binding = lv_malloc(sizeof(*binding));
    if (!binding) return false;
    *binding = config;
    lv_obj_set_scrollable(surface, false);
    make_surface(surface);
    if (lv_obj_add_event_cb(surface, handle_pointer, LV_EVENT_ALL, binding)) return true;
    lv_free(binding);
    return false;
}

void play_gesture_attach_hold(lv_obj_t *surface, play_hold_cb_t cb)
{
    attach(surface, (gesture_binding_t){.hold = cb});
}

void play_gesture_attach(lv_obj_t *surface, play_gesture_mode_t mode, play_gesture_cb_t cb)
{
    attach(surface, (gesture_binding_t){.mode = mode, .dispatch = cb});
}

void play_gesture_attach_stats(lv_obj_t *surface, int split_x, play_gesture_cb_t cb)
{
    attach(surface, (gesture_binding_t){.mode = PLAY_GESTURE_STATS, .split_x = split_x, .dispatch = cb});
}

bool play_gesture_attach_count_editor(lv_obj_t *surface, play_count_editor_cb_t cb)
{
    return surface && cb && attach(surface, (gesture_binding_t){.mode = PLAY_GESTURE_COUNT, .editor = cb});
}

static bool completed_input(lv_event_t *event, bool allow_hold)
{
    lv_obj_t *surface = lv_event_get_current_target(event);
    lv_indev_t *indev = lv_event_get_indev(event);
    return lv_event_get_target(event) == surface &&
           (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER ||
            (accepted_surface == surface && accepted_event == lv_event_get_code(event) &&
             (allow_hold || !accepted_hold)));
}

static void require_completed_input(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code != LV_EVENT_CLICKED && code != LV_EVENT_GESTURE_UP && code != LV_EVENT_GESTURE_DOWN &&
        code != LV_EVENT_GESTURE_LEFT && code != LV_EVENT_GESTURE_RIGHT) return;

    if (!completed_input(event, false)) lv_event_stop_processing(event);
    accepted_surface = NULL;
}

static void require_stationary_click(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED && !completed_input(event, true))
        lv_event_stop_processing(event);
}

static bool listen_once(lv_obj_t *surface, lv_event_cb_t cb)
{
    uint32_t count = lv_obj_get_event_count(surface);
    for (uint32_t i = 0; i < count; ++i) {
        if (lv_event_dsc_get_cb(lv_obj_get_event_dsc(surface, i)) == cb) return true;
    }
    return lv_obj_add_event_cb(surface, cb, LV_EVENT_ALL, NULL) != NULL;
}

bool play_gesture_enable(lv_obj_t *surface)
{
    make_surface(surface);
    return listen_once(surface, handle_pointer);
}

void play_gesture_on_button(lv_obj_t *button, lv_event_cb_t clicked, intptr_t data)
{
    if (play_gesture_enable(button) && listen_once(button, require_stationary_click))
        lv_obj_add_event_cb(button, clicked, LV_EVENT_CLICKED, (void *)data);
}

void play_gesture_on(lv_obj_t *surface, play_input_t input, lv_event_cb_t cb, intptr_t data)
{
    lv_obj_set_scrollable(surface, false);
    if (!play_gesture_enable(surface) || !listen_once(surface, require_completed_input)) return;
    lv_obj_add_event_cb(surface, cb, input_events[input], (void *)data);
}

void play_gesture_set_navigation(play_navigation_cb_t cb)
{
    navigation = cb;
}
