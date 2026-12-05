#include "screen_timeout.h"
#include "battery_ui.h"
#include "ui_theme.h"

// A black AMOLED frame extinguishes the pixels without disturbing the panel's
// brightness setting, touch interrupts or the rest of the game.
static lv_obj_t *cover;
static bool revealing, painted;
static uint32_t awake_since;
static uint8_t interval;
static battery_kind_t previous;

static void reveal(void)
{
    if (revealing || !cover || lv_obj_is_hidden(cover)) return;
    awake_since = lv_tick_get();
    revealing = true;
    painted = false;
    // Continue intercepting new touches until the underlying view is drawn.
    lv_obj_set_style_bg_opa(cover, LV_OPA_TRANSP, 0);
}

static void wake_press(lv_event_t *event)
{
    lv_indev_t *input = lv_event_get_indev(event);
    if (input) lv_indev_wait_release(input);
    reveal();
}

static void drawn(lv_event_t *event)
{
    (void)event;
    if (revealing) painted = true;
}

static void blank(void)
{
    if (!cover) {
        cover = lv_obj_create(lv_layer_sys());
        if (!cover) return;
        if (!lv_obj_add_event_cb(cover, wake_press, LV_EVENT_PRESSED, NULL) ||
            !lv_obj_add_event_cb(cover, drawn, LV_EVENT_DRAW_POST, NULL)) {
            lv_obj_delete(cover);
            cover = NULL;
            return;
        }
        lv_obj_null_on_delete(&cover);
        lv_obj_remove_style_all(cover);
        lv_obj_set_size(cover, lv_pct(100), lv_pct(100));
        lv_obj_set_scrollable(cover, false);
        lv_obj_set_clickable(cover, true);
        lv_obj_set_style_bg_color(cover, lv_color_black(), 0);
    }
    revealing = false;
    lv_obj_set_style_bg_opa(cover, LV_OPA_COVER, 0);
    lv_obj_set_hidden(cover, false);
}

bool screen_timeout_service(uint8_t minutes, bool playing, bool key_down, battery_icon_t battery)
{
    bool warning = (battery.kind == BATTERY_LOW || battery.kind == BATTERY_CRITICAL) &&
                   previous != battery.kind;
    previous = battery.kind;
    bool covered = cover && !lv_obj_is_hidden(cover);
    bool reset = !playing || !minutes || minutes != interval || warning || key_down;
    interval = minutes;
    if (reset) {
        awake_since = lv_tick_get();
        if (covered) reveal();
    } else if (!covered) {
        uint32_t delay = minutes * 60000u;
        if (lv_tick_elaps(awake_since) >= delay && lv_display_get_inactive_time(NULL) >= delay &&
            !mtg_input_pressed()) blank();
    }
    if (covered && revealing && painted) lv_obj_set_hidden(cover, true);
    bool dark = cover && !lv_obj_is_hidden(cover) && !revealing;
    battery_ui_update(dark ? (battery_icon_t){0} : battery);
    return covered && key_down;
}
