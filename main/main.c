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
#include "board_display.h"
#include "board_touch.h"
#include "device_settings.h"
#include "device_update.h"
#include "update_ui.h"
#include "dice_screen.h"
#include "settings_ui.h"
#include "tracker_state.h"
#include "tracker_ui.h"
#include "transfer_ui.h"
#include "play_gesture.h"
#include "page_slide.h"
#include "ui_theme.h"

// KEY3 is the programmable side key, not the power/boot key.
#define SIDE_KEY_GPIO GPIO_NUM_18

static const char *TAG = "tracker";
static tracker_state_t tracker;
static side_button_t side_button;
static bool side_key_ready;
static lv_obj_t *play_screen;
static lv_obj_t *dice_screen;
static lv_obj_t *settings_screen;
static lv_obj_t *reset_screen;
static lv_obj_t *transfer_screen;
static lv_obj_t *settings_return_screen;
static uint8_t rendered_font;
static mtg_label_box_t reset_message;

static void refresh_fonts(void)
{
    if (rendered_font == mtg_font_current()) return;
    rendered_font = mtg_font_current();
    tracker_ui_refit();
    // Transfers is rebuilt on entry. Only an already open page has a draft.
    lv_obj_t *active = lv_screen_active();
    if (active == transfer_screen || (active == settings_screen && settings_return_screen == transfer_screen))
        transfer_ui_refit();
    mtg_label_box_refit(&reset_message);
    mtg_refit_actions(reset_screen);
}

static void close_dialog(lv_event_t *event)
{
    (void)event;
    refresh_fonts();
    lv_screen_load(lv_screen_active() == settings_screen ? settings_return_screen : play_screen);
}

static bool prepare_slide(lv_obj_t *from, lv_obj_t *to)
{
    if (from == transfer_screen && !transfer_ui_can_leave()) return false;
    if (to == transfer_screen) transfer_ui_prepare();
    return true;
}

static void confirm_reset(lv_event_t *event)
{
    (void)event;
    board_diagnostics_event(DIAG_CONFIRMED_RESET, 0);
    tracker_ui_reset();
    lv_screen_load(play_screen);
}

static void dice_entropy(lv_event_t *event)
{
    dice_entropy_visit(lv_event_get_code(event) == LV_EVENT_SCREEN_LOAD_START);
}

static void record_screen(lv_event_t *event)
{
    lv_obj_t *screen = lv_event_get_target(event);
    if (screen == play_screen) board_diagnostics_resume_play();
    else if (screen == dice_screen) board_diagnostics_page(DIAG_DICE);
    else if (screen == settings_screen) board_diagnostics_page(DIAG_SETTINGS);
    else if (screen == transfer_screen) board_diagnostics_page(DIAG_TRANSFERS);
    else if (screen == reset_screen) board_diagnostics_page(DIAG_RESET_DIALOG);
}

static void create_screens(void)
{
    rendered_font = mtg_font_current();
    play_screen = tracker_ui_create(&tracker);
    dice_screen = dice_screen_create(dice_entropy_word);
    lv_obj_add_event_cb(dice_screen, dice_entropy, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(dice_screen, dice_entropy, LV_EVENT_SCREEN_UNLOAD_START, NULL);
    lv_obj_add_event_cb(dice_screen, dice_entropy, LV_EVENT_DELETE, NULL);
    transfer_screen = transfer_ui_create();
    page_slide_init(transfer_screen, play_screen, dice_screen, prepare_slide);

    const settings_ui_callbacks_t hooks = {
        .set_brightness = device_settings_apply_brightness,
        .save_brightness = device_settings_save_brightness,
        .save_theme = device_settings_save_theme,
        .close = close_dialog,
    };
    device_settings_t saved = device_settings_get();
    settings_screen = settings_ui_create(saved.theme_id, saved.brightness, &hooks);

    reset_screen = mtg_screen_create();
    reset_message = mtg_dialog_message(reset_screen, "Reset tracker?");
    mtg_footer_action(reset_screen, "Cancel", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, close_dialog, 0);
    mtg_footer_action(reset_screen, "Reset", MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, confirm_reset, 0);

    lv_obj_t *screens[] = {play_screen, dice_screen, transfer_screen, settings_screen, reset_screen};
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
    refresh_fonts();
    // The first preview on the way back must already contain the committed
    // balance. Refresh the inactive tracker when a network decision lands.
    if (t && before != t->saved.phase &&
        (t->saved.phase == TRANSFER_ACCEPTED || t->saved.phase == TRANSFER_CREDITED ||
         t->saved.phase == TRANSFER_SENT || t->saved.phase == TRANSFER_RECEIVED))
        tracker_ui_balance_changed();
    settings_ui_refresh();
    bool covered = transfer_ui_overlay_active() || update_ui_active();
    transfer_ui_refresh();
    update_ui_service(lv_tick_get());
    bool modal = transfer_ui_overlay_active() || update_ui_active();
    dice_screen_set_covered(modal);
    if (!side_key_ready) return;
    bool down = gpio_get_level(SIDE_KEY_GPIO) == 0;
    side_button_event_t action = side_button_update(&side_button, down, lv_tick_get());
    // A key held across an offer must also be released before it can act.
    static bool suppress_key;
    if (covered || modal || suppress_key) {
        suppress_key = down || side_button.stable_pressed;
        return;
    }
    if (action == SIDE_BUTTON_NONE) return;
    board_diagnostics_event(DIAG_SIDE, action);
    lv_obj_t *page = page_slide_target();
    if (page == settings_screen || transfer_locked(t) || (t && t->uncertain) ||
        (action == SIDE_BUTTON_PRESS && page != play_screen)) return;

    page_slide_interrupt();
    if (action == SIDE_BUTTON_HOLD) settings_return_screen = page;
    lv_screen_load(action == SIDE_BUTTON_HOLD ? settings_screen : reset_screen);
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

    lv_display_t *display = board_display_start();
    ESP_ERROR_CHECK(display ? ESP_OK : ESP_FAIL);
    // BSP 2.0.1's bool wrapper returns the adapter's esp_err_t unchanged.
    // ESP_OK (zero) therefore appears false; call the adapter directly instead.
    ESP_ERROR_CHECK(esp_lv_adapter_lock(-1));
    device_settings_apply_saved();
    board_display_optimize(display);
    device_update_init();
    create_screens();
    update_ui_refresh();
    ESP_ERROR_CHECK(lv_timer_create(service, TRACKER_SERVICE_PERIOD_MS, NULL) ? ESP_OK : ESP_FAIL);
    esp_lv_adapter_unlock();
    ESP_LOGI(TAG, "%s screen ready", transfer_locked(device_transfers()) ? "Transfer" : "Play");
    // Returns only after touch registration. Pending firmware also needs
    // a timeout in case the input retry loop never succeeds.
    board_inputs_start(display);
    device_update_inputs_ready(side_key_ready);
}
