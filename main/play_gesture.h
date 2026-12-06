#pragma once
#include "lvgl.h"

typedef enum {
    PLAY_GESTURE_COUNT,
    PLAY_GESTURE_STATS,
    PLAY_GESTURE_STAT_EDITOR, // Same stat gestures on an editor that stays on its page.
} play_gesture_mode_t;

typedef enum {
    PLAY_ADJUST_COUNT,
    PLAY_ADJUST_PAIR,
    PLAY_ADJUST_POWER,
    PLAY_ADJUST_TOUGHNESS,
} play_gesture_action_t;

typedef void (*play_gesture_cb_t)(play_gesture_action_t action, int delta);

typedef enum {
    PLAY_INPUT_TAP,
    PLAY_INPUT_SWIPE_UP,
    PLAY_INPUT_SWIPE_DOWN,
} play_input_t;

// Attach once to a section. A touch is interpreted relative to that section's
// bounds at press time. Interactive children can handle their own events.
void play_gesture_attach(lv_obj_t *surface, play_gesture_mode_t mode, play_gesture_cb_t cb);
// A side column can move the displayed power/toughness pair off center.
// Split vertical swipes at this local x coordinate without shrinking the tap area.
void play_gesture_attach_stats(lv_obj_t *surface, int split_x, play_gesture_cb_t cb);
// A modal editor uses the same upper/lower count taps and holds, ignores
// horizontal drags, and receives its own surface for per-editor state.
typedef void (*play_count_editor_cb_t)(lv_obj_t *surface, int delta);
bool play_gesture_attach_count_editor(lv_obj_t *surface, play_count_editor_cb_t cb);
// A stationary hold takes ownership from tap and page navigation. Install
// before registering tap/swipe actions. Points are in screen coordinates.
typedef enum { PLAY_HOLD_START, PLAY_HOLD_MOVE, PLAY_HOLD_END, PLAY_HOLD_CANCEL } play_hold_phase_t;
typedef void (*play_hold_cb_t)(lv_obj_t *surface, play_hold_phase_t phase, lv_point_t point);
void play_gesture_attach_hold(lv_obj_t *surface, play_hold_cb_t cb);

// Subscribe to a completed touch on a passive surface. Multiple inputs can
// share the same surface. Each contact delivers at most one of them.
void play_gesture_on(lv_obj_t *surface, play_input_t input, lv_event_cb_t cb, intptr_t data);
// Let a native control or screen background participate in horizontal navigation.
// Its existing click/hold and scroll behavior still applies to other contacts.
bool play_gesture_enable(lv_obj_t *surface);
// A native button also accepts a stationary long press on lift. Scrolling,
// swiping and canceled contacts cannot activate it.
void play_gesture_on_button(lv_obj_t *button, lv_event_cb_t clicked, intptr_t data);
typedef enum { PLAY_NAV_DRAG, PLAY_NAV_RELEASE, PLAY_NAV_CANCEL } play_navigation_phase_t;
typedef void (*play_navigation_cb_t)(lv_obj_t *screen, play_navigation_phase_t phase,
                                     int32_t dx, int32_t pixels_per_second);
// Report motion from the original press point after the horizontal axis locks.
void play_gesture_set_navigation(play_navigation_cb_t cb);
// Register the single upward swipe destination while its panel exists.
// A release inside it from below takes priority over the source's swipe.
void play_gesture_swipe_up_into(lv_obj_t *panel, void (*action)(void));
// A controller can briefly replay the last point across a failed read. Wait
// for a fresh down sample before advancing any numeric hold at that point.
void play_gesture_set_sample_confirmed(lv_indev_t *finger, bool confirmed);
bool play_gesture_sample_confirmed(lv_indev_t *finger);
// Stop any active edit before transitioning to another view.
void play_gesture_cancel(void);
