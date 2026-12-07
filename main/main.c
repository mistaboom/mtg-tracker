#include <inttypes.h>
#include "driver/gpio.h"
#include "board_diagnostics.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_random.h"
#include "dice_entropy.h"
#ifdef ESP_PLATFORM
#include "board_restart.h"
#include "fw_esp.h"
#endif
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "esp_lv_adapter.h"
#include "screen_timeout.h"
#include "shutdown_key.h"
#include "board_battery.h"
#include "board_display.h"
#include "board_touch.h"
#include "device_settings.h"
#include "device_power.h"
#include "device_update.h"
#include "device_wifi.h"
#include "update_ui.h"
#include "dice_screen.h"
#include "settings_ui.h"
#include "tracker_state.h"
#include "tracker_ui.h"
#include "tracker_quick.h"
#include "quick_history.h"
#include "transfer_ui.h"
#include "play_gesture.h"
#include "page_slide.h"
#include "ui_theme.h"

// KEY3 is the programmable side key, not the power/boot key.
#define SIDE_KEY_GPIO GPIO_NUM_18
// T1 inverts the middle PWR key onto SYS_OUT. The board supplies the pull-up.
#define POWER_KEY_GPIO GPIO_NUM_16

static const char *TAG = "tracker";
static tracker_state_t tracker;
static side_button_t side_button;
static bool side_key_ready, power_key_ready;
static lv_obj_t *play_screen;
static lv_obj_t *dice_screen;
static lv_obj_t *settings_screen;
static lv_obj_t *quick_screen, *quick_origin;
static lv_obj_t *transfer_screen;
static lv_obj_t *settings_return_screen;
static uint8_t rendered_font;

static void refresh_fonts(void)
{
    // Some editors rebuild their controls to fit a new face. Keep the
    // original action alive until a held gesture has completed.
    if (rendered_font == mtg_font_current() || mtg_input_pressed()) return;
    rendered_font = mtg_font_current();
    page_slide_invalidate_snapshot();
    tracker_ui_refit();
    dice_screen_refit();
    // Transfers is rebuilt on entry. Only an already open page has a draft.
    lv_obj_t *active = lv_screen_active();
    lv_obj_t *under = active == settings_screen ? settings_return_screen : active;
    if (under == transfer_screen || page_slide_target() == transfer_screen ||
        (under == quick_screen && quick_origin == transfer_screen))
        transfer_ui_refit();
    if (quick_origin == play_screen && (active == quick_screen ||
        (active == settings_screen && settings_return_screen == quick_screen)))
        tracker_quick_refit();
}

static lv_obj_t *available_page(lv_obj_t *page)
{
    bool transfers = page == transfer_screen || (page == quick_screen && quick_origin == transfer_screen);
    if (transfers && !device_group()->saved.id && !transfer_locked(device_transfers())) return play_screen;
    return page;
}

static void close_dialog(lv_event_t *event)
{
    (void)event;
    refresh_fonts();
    lv_obj_t *target = available_page(lv_screen_active() == settings_screen ? settings_return_screen : play_screen);
    if (target == quick_screen && quick_origin == play_screen) tracker_quick_refresh(true);
    lv_screen_load(target);
}

static void return_to_play(void)
{
    refresh_fonts();
    // Return to an unfinished transfer editor if it needs a decision.
    bool editor = settings_return_screen == transfer_screen && !transfer_ui_can_leave();
    lv_screen_load(available_page(editor ? transfer_screen : play_screen));
}

static bool prepare_slide(lv_obj_t *from, lv_obj_t *to)
{
    if (from == transfer_screen && !transfer_ui_can_leave()) return false;
    if (to == transfer_screen && available_page(to) != to) return false;
    if (to == transfer_screen) transfer_ui_prepare();
    return true;
}

static page_slide_effect_t slide_effect(lv_obj_t *page, lv_obj_t *neighbor)
{
    if (page == play_screen && neighbor == transfer_screen) return mtg_fade_section;
    return NULL;
}

static void close_quick(lv_event_t *event)
{
    (void)event;
    lv_screen_load(available_page(quick_origin));
}

static void open_quick(lv_obj_t *origin)
{
    quick_origin = origin;
    lv_obj_clean(quick_screen);
    if (origin == dice_screen) dice_screen_quick(quick_screen, close_quick);
    else if (origin == transfer_screen) transfer_ui_quick(quick_screen, close_quick);
    else tracker_quick_open(quick_screen, &tracker, close_quick);
    lv_screen_load(quick_screen);
}

static void dice_entropy(lv_event_t *event)
{
    lv_obj_t *page = lv_event_get_target(event);
    if (page == dice_screen || (page == quick_screen && quick_origin == dice_screen))
        dice_entropy_visit(lv_event_get_code(event) == LV_EVENT_SCREEN_LOAD_START);
}

static void record_screen(lv_event_t *event)
{
    lv_obj_t *screen = lv_event_get_target(event);
    if (screen == play_screen) board_diagnostics_resume_play();
    else if (screen == dice_screen) board_diagnostics_page(DIAG_DICE);
    else if (screen == settings_screen) board_diagnostics_page(DIAG_SETTINGS);
    else if (screen == transfer_screen) board_diagnostics_page(DIAG_TRANSFERS);
    else if (screen == quick_screen) board_diagnostics_page(DIAG_RESET_DIALOG);
}

static void transfer_power(lv_event_t *event)
{
    (void)event;
    page_slide_interrupt();
    settings_return_screen = transfer_screen;
    settings_ui_open_power();
    lv_screen_load(settings_screen);
}

static void create_screens(void)
{
    rendered_font = mtg_font_current();
    play_screen = tracker_ui_create(&tracker);
    dice_screen = dice_screen_create(dice_entropy_word);
    dice_screen_set_motion(device_settings_get().motion);
    lv_obj_add_event_cb(dice_screen, dice_entropy, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(dice_screen, dice_entropy, LV_EVENT_SCREEN_UNLOAD_START, NULL);
    lv_obj_add_event_cb(dice_screen, dice_entropy, LV_EVENT_DELETE, NULL);
    transfer_screen = transfer_ui_create(close_dialog, transfer_power);
    page_slide_init(transfer_screen, play_screen, dice_screen, prepare_slide, slide_effect);

    const settings_ui_callbacks_t hooks = {
        .set_brightness = device_settings_apply_brightness,
        .save_brightness = device_settings_save_brightness,
        .save_theme = device_settings_save_theme,
        .close = close_dialog,
        .play = return_to_play,
    };
    settings_screen = settings_ui_create(&hooks);

    quick_screen = mtg_screen_create();
    quick_origin = play_screen;
    lv_obj_add_event_cb(quick_screen, dice_entropy, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(quick_screen, dice_entropy, LV_EVENT_SCREEN_UNLOAD_START, NULL);
    lv_obj_add_event_cb(quick_screen, dice_entropy, LV_EVENT_DELETE, NULL);

    lv_obj_t *screens[] = {play_screen, dice_screen, transfer_screen, settings_screen, quick_screen};
    for (unsigned i = 0; i < sizeof(screens) / sizeof(*screens); ++i)
        lv_obj_add_event_cb(screens[i], record_screen, LV_EVENT_SCREEN_LOAD_START, NULL);

    transfer_t *t = device_transfers();
    if (transfer_locked(t)) {
        transfer_ui_prepare();
        lv_screen_load(transfer_screen);
    } else lv_screen_load(play_screen);
}

// LVGL timers and event handlers run under the adapter's LVGL lock.
// Keep the model and UI on this single task; no GPIO ISR touches LVGL.
static void service(lv_timer_t *timer)
{
    (void)timer;
    board_diagnostics_tick();
    transfer_t *t = device_transfers();
    transfer_phase_t before = t ? t->saved.phase : TRANSFER_IDLE;
    device_settings_service(lv_tick_get(), settings_ui_brightness_preview());
    quick_history_tick(lv_tick_get(), &tracker.active);
    refresh_fonts();
    device_settings_t power = device_settings_get();
    dice_screen_set_motion(power.motion);
    // The first preview on the way back must already contain the committed
    // balance. Refresh the inactive tracker when a network decision lands.
    if (t && before != t->saved.phase &&
        (t->saved.phase == TRANSFER_ACCEPTED || t->saved.phase == TRANSFER_CREDITED ||
         t->saved.phase == TRANSFER_SENT || t->saved.phase == TRANSFER_RECEIVED))
        tracker_ui_balance_changed();
    settings_ui_refresh();
    bool covered = transfer_ui_overlay_active() || update_ui_active();
    transfer_ui_refresh();
    bool down = side_key_ready && gpio_get_level(SIDE_KEY_GPIO) == 0;
    update_ui_service(lv_tick_get(), down || side_button.stable_pressed);
    bool modal = transfer_ui_overlay_active() || update_ui_active();
    if (!modal && lv_screen_active() == quick_screen && quick_origin == play_screen)
        tracker_quick_refresh(false);
    bool shutting_down = shutdown_key_active();
    dice_screen_set_covered(modal || shutting_down);
    bool playing = !modal && !shutting_down && device_pair_status()->state != PAIR_REQUEST &&
                   tracker_ui_playing() && page_slide_target() == play_screen;
    // Leave open editors, active gestures and higher-priority decisions alone.
    // Use the same delivery page for an incoming change and a later review.
    if (playing && !down && !side_button.stable_pressed && !mtg_input_pressed() &&
        !transfer_locked(t) && device_power_needs_review()) {
        page_slide_interrupt();
        settings_return_screen = play_screen;
        settings_ui_open_delivery();
        lv_screen_load(settings_screen);
        playing = false;
    }
    bool power_down = power_key_ready && gpio_get_level(POWER_KEY_GPIO) != 0;
    // The startup overlay already displays the same battery sample at full size.
    battery_icon_t icon = update_ui_starting() ? (battery_icon_t){0} : board_battery_icon();
    bool wake_key = screen_timeout_service(power.timeout_minutes, playing, down || power_down, icon);
    shutdown_key_service(power_down, down || side_button.stable_pressed, lv_tick_get());
    if (!side_key_ready) return;
    side_button_event_t action = side_button_update(&side_button, down, lv_tick_get());
    // A wake or an interrupted press needs a stable release. A single
    // bouncing up sample must not turn the same hold into Settings.
    static bool suppress_key;
    if (covered || modal || shutting_down || shutdown_key_active() || wake_key || suppress_key) {
        suppress_key = down || side_button.stable_pressed ||
                       lv_tick_elaps(side_button.raw_since) < SIDE_BUTTON_DEBOUNCE_MS;
        return;
    }
    if (action == SIDE_BUTTON_NONE) return;
    board_diagnostics_event(DIAG_SIDE, action);
    lv_obj_t *page = page_slide_target();
    if (page == settings_screen) return;
    if (page == quick_screen && action == SIDE_BUTTON_PRESS) {
        page_slide_interrupt();
        close_quick(NULL);
        return;
    }
    if (transfer_locked(t) || (t && t->uncertain)) return;
    if (action == SIDE_BUTTON_HOLD) {
        page_slide_interrupt();
        settings_return_screen = page;
        lv_screen_load(settings_screen);
    } else if (page == play_screen || (page == dice_screen && !mtg_input_pressed()) ||
               (page == transfer_screen && transfer_ui_can_quick())) {
        page_slide_interrupt();
        open_quick(page);
    }
}

void app_main(void)
{
#ifdef ESP_PLATFORM
    fw_esp_watch_boot();
#endif
    device_settings_load();
#ifdef ESP_PLATFORM
    board_restart_log();
#endif
    tracker_reset(&tracker);
    device_transfers_load(&tracker);
    quick_history_load();
    ESP_LOGI(TAG, "Initial count %" PRId32 ", mode %u, name '%s', markers %u",
             tracker.active.quantity, (unsigned)tracker.active.mode, tracker.active.name,
             (unsigned)tracker.active.used);

    gpio_config_t side_config = {
        .pin_bit_mask = 1ULL << SIDE_KEY_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&side_config);
    side_key_ready = err == ESP_OK;
    if (!side_key_ready) ESP_LOGE(TAG, "KEY3 unavailable: %s", esp_err_to_name(err));
    // Consume the entire power-on press, even if a pending transfer skips
    // the startup screen. The next distinct press works as usual.
    bool held_at_boot = side_key_ready && gpio_get_level(SIDE_KEY_GPIO) == 0;
    side_button = (side_button_t){
        .raw_pressed = held_at_boot, .stable_pressed = held_at_boot, .fired = held_at_boot,
    };

    gpio_config_t power_config = {
        .pin_bit_mask = 1ULL << POWER_KEY_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&power_config);
    power_key_ready = err == ESP_OK;
    if (power_key_ready) ESP_LOGI(TAG, "PWR input ready, pressed=%d", gpio_get_level(POWER_KEY_GPIO));
    else ESP_LOGW(TAG, "PWR input unavailable: %s", esp_err_to_name(err));
    shutdown_key_init();

    lv_display_t *display = board_display_start();
    ESP_ERROR_CHECK(display ? ESP_OK : ESP_FAIL);
    // BSP 2.0.1's bool wrapper returns the adapter's esp_err_t unchanged.
    // ESP_OK (zero) therefore appears false; call the adapter directly instead.
    ESP_ERROR_CHECK(esp_lv_adapter_lock(-1));
    device_settings_apply_saved();
#ifdef ESP_PLATFORM
    device_settings_t saved = device_settings_get();
    ESP_LOGI(TAG, "Power settings loaded=%d radio=%d motion=%d timeout_min=%u brightness=%u theme=%u",
             device_group_storage_ok(), saved.radio, saved.motion, (unsigned)saved.timeout_minutes,
             (unsigned)saved.brightness, (unsigned)saved.theme_id);
#endif
    board_display_optimize(display);
    device_update_init();
    create_screens();
    update_ui_begin(held_at_boot);
    ESP_ERROR_CHECK(lv_timer_create(service, TRACKER_SERVICE_PERIOD_MS, NULL) ? ESP_OK : ESP_FAIL);
#ifdef ESP_PLATFORM
    board_display_reveal(display);
    ESP_ERROR_CHECK(esp_lv_adapter_start());
#endif
    esp_lv_adapter_unlock();
    ESP_LOGI(TAG, "%s screen ready", transfer_locked(device_transfers()) ? "Transfer" : "Play");
    // Returns only after touch registration. Pending firmware also needs
    // a timeout in case the input retry loop never succeeds.
    board_inputs_start(display);
    device_update_inputs_ready(side_key_ready);
}
