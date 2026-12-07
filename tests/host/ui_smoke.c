#include "src/draw/lv_draw_buf_private.h"
// Run the real app entry point and UI against native LVGL, a fake board, and settings NVS.
#include <assert.h>
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "../../main/main.c"
#include "device_power.h"
#include "group_radio.h"
#include "board_motion.h"
#include "board_battery.h"
#include "dice_roll.h"
#include "keyboard_ui.h"
#include "number_picker.h"
#include "play_gesture.h"
#include "play_markers.h"
#include "section_stack.h"
#include "settings_backend.h"
#include "bootloader_random.h"
#include "theme_catalog.h"
#include "nvs.h"

// Script worker snapshots behind the same command boundary as the board.
// The installer and command mailbox themselves have separate host tests.
static struct {
    update_snapshot_t view;
    bool block, busy, fail, inputs, restart;
    unsigned choices, checks, leaves, requests, downloads;
} update;

static bool simulate_boot_check;

void device_update_init(void)
{
    memset(&update, 0, sizeof(update));
    update.block = simulate_boot_check;
    update.view = (update_snapshot_t){.development = simulate_boot_check,
                                      .state = UPDATE_IDLE, .running = "42", .radio = true,
                                      .verified = true, .progress = -1};
}

void device_update_inputs_ready(bool ok) { update.inputs = ok; }
void device_update_tick(uint32_t now, bool busy) { (void)now; update.busy = busy; }
bool device_update_prepare_radio_off(void) { return !update.view.busy && !update.view.verifying; }
void device_update_release_radio(void) {}
update_snapshot_t device_update_snapshot(void)
{
    update_snapshot_t v = update.view;
    v.radio &= device_wireless_enabled();
    return v;
}
bool device_update_ready(void) { return update.view.state == UPDATE_READY; }
bool device_update_block_input(void) { return update.block; }
bool device_update_choice_failed(void) { return update.view.choice_failed; }
uint32_t device_update_version(void) { return device_update_ready() ? update.view.candidate.version : 0; }
int device_update_progress(void) { return update.view.progress; }

uint64_t device_update_check(void)
{
    update_snapshot_t *v = &update.view;
    ++update.checks;
    if (!v->verified || !v->radio || v->draining || v->state == UPDATE_CHECKING ||
        v->state == UPDATE_DOWNLOADING || v->state == UPDATE_READY || v->state == UPDATE_DEFERRED) return 0;
    v->state = UPDATE_CHECKING;
    v->failed_trial = 0;
    v->verification_failed = false;
    v->candidate = (update_identity_t){.ticket = update.checks};
    v->internet = v->nearby = SOURCE_IDLE;
    v->internet_version = v->nearby_version = 0;
    v->source = UPDATE_NONE;
    v->busy = true;
    return v->candidate.ticket;
}

void device_update_leave(uint64_t ticket)
{
    update_snapshot_t *v = &update.view;
    if (ticket && ticket == v->candidate.ticket && (v->state == UPDATE_CHECKING || v->state == UPDATE_OFFER)) {
        ++update.leaves;
        v->state = UPDATE_IDLE;
        v->busy = false;
        v->candidate = (update_identity_t){0};
    }
}

bool device_update_download(update_identity_t shown)
{
    ++update.requests;
    update_snapshot_t *v = &update.view;
    if (v->state != UPDATE_OFFER || shown.ticket != v->candidate.ticket ||
        shown.version != v->candidate.version ||
        memcmp(shown.digest, v->candidate.digest, sizeof shown.digest)) return false;
    ++update.downloads;
    v->state = UPDATE_DOWNLOADING;
    v->busy = true;
    v->progress = 0;
    return true;
}

static void stage_update(uint32_t version)
{
    update.view.state = UPDATE_READY;
    update.view.candidate.version = version;
    update.view.busy = update.view.verifying = false;
    update.view.progress = 100;
}

bool device_update_choose(bool restart)
{
    assert((device_update_ready() || (restart && update.view.state == UPDATE_DEFERRED)) &&
           !update.block && !update.busy);
    update.view.choice_failed = update.fail;
    if (update.fail) return true; // Queued, then failed in the worker.
    ++update.choices;
    update.restart = update.block = restart;
    if (restart) update.view.startup = UPDATE_BOOT_RESTART;
    if (!restart) update.view.state = UPDATE_DEFERRED;
    return true;
}

void board_diagnostics_event(diagnostic_event_t event, uint32_t value) { (void)event; (void)value; }
static bool private_touch;
void board_touch_private(bool active) { private_touch = active; }

static battery_icon_t simulated_battery;
static int simulated_percent = -1;
int board_battery_percent(bool *charging)
{
    if (charging) *charging = simulated_battery.kind == BATTERY_CHARGING;
    return simulated_percent;
}
battery_icon_t board_battery_icon(void) { return simulated_battery; }

bool host_entropy_active;
static int key_level = 1;
static bool power_key_level, power_ack;
static unsigned shutdown_requests;

bool board_power_off(void)
{
    assert(!power_key_level);
    ++shutdown_requests;
    return power_ack;
}
static lv_display_t *display;
static lv_obj_t *last_flushed_screen;
static uint16_t framebuffer[480 * 480];
static uint16_t wire_frame[480 * 480];
static bool compare_swapped;
static bool matrix_run, audit_graphics;
static unsigned audited_frames;
static const char *audit_journey;
static void compare_damage(void);
static void round_dice_test_area(lv_event_t *event);
static unsigned flush_count;
static lv_indev_t *touch;
static void (*before_touch_attach)(void);
static lv_point_t finger;
static bool touching;

// A clocked 50 Hz fake sensor on the real UI clock. Reading drains the
// available samples just as it does with the board worker's queue.
static struct {
    bool active, available;
    unsigned starts, stops, polls;
    uint32_t next_ms;
    dice_vec3_t acceleration, gyro;
} imu;

uint32_t board_motion_now_ms(void)
{
    return lv_tick_get();
}

void board_motion_init(void)
{
    memset(&imu, 0, sizeof(imu));
    imu.available = true;
    imu.acceleration.z = 1;
}

void board_motion_request(bool enabled, bool visiting)
{
    bool active = enabled && visiting;
    if (imu.active == active) return;
    imu.active = active;
    if (active) {
        ++imu.starts;
        imu.next_ms = board_motion_now_ms();
    } else {
        ++imu.stops;
    }
}

bool board_motion_read(board_motion_sample_t *sample)
{
    assert(imu.active);
    ++imu.polls;
    if (!imu.available || (int32_t)(board_motion_now_ms() - imu.next_ms) < 0) return false;
    *sample = (board_motion_sample_t){
        .time_ms = imu.next_ms, .x_g = imu.acceleration.x,
        .y_g = imu.acceleration.y, .z_g = imu.acceleration.z,
        .gyro_x_rad_s = imu.gyro.x, .gyro_y_rad_s = imu.gyro.y, .gyro_z_rad_s = imu.gyro.z
    };
    imu.next_ms += 20;
    return true;
}

// The real screen uses this board function. A stray second roll or a swipe
// interpreted as a tap will try to read past the end of the supplied throw.
static uint32_t dice_words[3];
static unsigned next_word = 3;
static bool rng_stuck;
static unsigned stuck_reads;
static bool soak_mode;
static uint32_t input_seed, roll_seed;

static uint32_t random_step(uint32_t *seed)
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 17;
    *seed ^= *seed << 5;
    return *seed;
}

uint32_t esp_random(void)
{
    if (rng_stuck) {
        ++stuck_reads;
        return 0;
    }
    if (soak_mode) return random_step(&roll_seed);
    assert(next_word < sizeof(dice_words) / sizeof(*dice_words));
    return dice_words[next_word++];
}

static void supply_throw(unsigned sides, unsigned outcome, uint32_t motion)
{
    assert(next_word == 3 && sides >= 2 && outcome >= 1 && outcome <= sides);
    dice_words[0] = 0;             // Short tail of the RNG range: reject.
    dice_words[1] = sides + outcome - 1;
    dice_words[2] = motion;
    next_word = (0u - sides) % sides ? 0 : 1; // Powers of two accept every word.
}

esp_err_t gpio_config(const gpio_config_t *config)
{
    if (config->pin_bit_mask == (1ULL << GPIO_NUM_16)) {
        assert(config->mode == GPIO_MODE_INPUT && config->pull_up_en == GPIO_PULLUP_DISABLE);
        return ESP_OK;
    }
    assert(config->pin_bit_mask == (1ULL << GPIO_NUM_18));
    assert(config->pull_up_en == GPIO_PULLUP_ENABLE);
    return ESP_OK;
}
int gpio_get_level(int pin)
{
    if (pin == GPIO_NUM_16) return power_key_level;
    assert(pin == GPIO_NUM_18);
    return key_level;
}
static void flush(lv_display_t *disp, const lv_area_t *area, uint8_t *pixels)
{
    ++flush_count;
    if (pixels != (uint8_t *)framebuffer) {
        const uint16_t *src = (const uint16_t *)pixels;
        int width = lv_area_get_width(area);
        for (int y = area->y1; y <= area->y2; ++y) {
            uint16_t *dst = &framebuffer[y * MTG_SCREEN_SIZE + area->x1];
            if (compare_swapped) {
                for (int x = 0; x < width; ++x)
                    dst[x] = (uint16_t)((src[x] >> 8) | (src[x] << 8));
            } else {
                memcpy(dst, src, width * sizeof(*src));
            }
            src += width;
        }
    }
    last_flushed_screen = lv_display_get_screen_active(disp);
    lv_display_flush_ready(disp);
}
static void read_touch(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point = finger;
    data->state = touching ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}
void board_display_optimize(lv_display_t *disp) { (void)disp; }
static unsigned frame_requests;
void board_display_present_frame(lv_display_t *disp)
{
    assert(disp == display);
    ++frame_requests;
}
static unsigned region_requests;
static lv_area_t last_region;
void board_display_present_region(lv_display_t *disp, const lv_area_t *area)
{
    assert(disp == display);
    last_region = *area;
    ++region_requests;
}
static void assert_list_presented(lv_obj_t *list, unsigned before)
{
    lv_area_t viewport;
    lv_obj_get_coords(list, &viewport);
    assert(region_requests > before);
    assert(last_region.x1 == viewport.x1 && last_region.x2 == viewport.x2);
    assert(last_region.y1 == viewport.y1 && last_region.y2 == viewport.y2);
}
lv_display_t *board_display_start(void)
{
    display = lv_display_create(480, 480);
    lv_display_set_color_format(display, compare_swapped ? LV_COLOR_FORMAT_RGB565_SWAPPED : LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, compare_swapped ? wire_frame : framebuffer, NULL, sizeof(framebuffer),
                           LV_DISPLAY_RENDER_MODE_FULL);
    if (audit_graphics || simulate_boot_check) {
        lv_display_set_buffers(display, wire_frame, NULL, MTG_SCREEN_SIZE * 128 * sizeof(uint16_t),
                               LV_DISPLAY_RENDER_MODE_PARTIAL);
        lv_display_add_event_cb(display, round_dice_test_area, LV_EVENT_INVALIDATE_AREA, NULL);
    }
    lv_display_set_flush_cb(display, flush);
    return display;
}
void board_inputs_start(lv_display_t *disp)
{
    assert(disp == display && (lv_screen_active() == play_screen || lv_screen_active() == transfer_screen));
    if (before_touch_attach) before_touch_attach();
    board_motion_init();
    touch = lv_indev_create();
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, read_touch);
}
static bool adapter_locked;
esp_err_t esp_lv_adapter_lock(int32_t timeout)
{
    assert(timeout == -1 && !adapter_locked);
    adapter_locked = true;
    return ESP_OK;
}
void esp_lv_adapter_unlock(void)
{
    assert(adapter_locked);
    adapter_locked = false;
}

static void step(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 10) {
        lv_tick_inc(10);
        lv_timer_handler();
        if (audit_graphics) compare_damage();
    }
}
static void finger_down(int x, int y)
{
    finger = (lv_point_t){x, y};
    touching = true;
    step(60);
}

static void finger_move(int x, int y)
{
    finger = (lv_point_t){x, y};
    step(60);
}

static void finger_up(void)
{
    touching = false;
    step(80);
}

static void tap(int x, int y)
{
    finger_down(x, y);
    finger_up();
}

static void swipe(int x, int y, int end_x, int end_y)
{
    finger_down(x, y);
    finger_move(end_x, end_y);
    finger_up();
    step(180); // Allow the page to settle after a horizontal gesture.
}

static void screenshot_pixels(const char *name, const uint16_t *pixels)
{
    FILE *file = fopen(name, compare_swapped ? "rb" : "wb");
    assert(file);
    static const char header[] = "P6\n480 480\n255\n";
    if (compare_swapped) {
        char expected[sizeof(header) - 1];
        assert(fread(expected, 1, sizeof(expected), file) == sizeof(expected));
        assert(!memcmp(expected, header, sizeof(expected)));
    } else {
        fputs(header, file);
    }
    for (unsigned y = 0; y < MTG_SCREEN_SIZE; ++y) {
        unsigned char row[3 * MTG_SCREEN_SIZE];
        for (unsigned x = 0; x < MTG_SCREEN_SIZE; ++x) {
            uint16_t pixel = pixels[y * MTG_SCREEN_SIZE + x];
            row[3*x] = ((pixel >> 11) & 31) * 255 / 31;
            row[3*x + 1] = ((pixel >> 5) & 63) * 255 / 63;
            row[3*x + 2] = (pixel & 31) * 255 / 31;
        }
        if (compare_swapped) {
            unsigned char expected[sizeof(row)];
            assert(fread(expected, 1, sizeof(expected), file) == sizeof(expected));
            if (memcmp(expected, row, sizeof(row))) {
                fprintf(stderr, "Swapped RGB565 differs in %s on row %u\n", name, y);
                assert(false);
            }
        } else {
            assert(fwrite(row, 1, sizeof(row), file) == sizeof(row));
        }
    }
    fclose(file);
}

static void screenshot(const char *name)
{
    lv_refr_now(display);
    if (!matrix_run) screenshot_pixels(name, framebuffer);
}

static lv_obj_t *label_on(lv_obj_t *root, const char *text)
{
    for (unsigned i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *o = lv_obj_get_child(root, i);
        if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), text)) return o;
        lv_obj_t *found = label_on(o, text);
        if (found) return found;
    }
    return NULL;
}

static lv_obj_t *find_button(lv_obj_t *root, const char *text)
{
    for (unsigned i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *child = lv_obj_get_child(root, i);
        lv_obj_t *found = find_button(child, text);
        if (found) return found;
        if (lv_obj_check_type(child, &lv_button_class) && label_on(child, text)) return child;
    }
    return NULL;
}

static lv_obj_t *button(const char *text)
{
    return find_button(lv_screen_active(), text);
}

static lv_point_t center(lv_obj_t *o)
{
    lv_obj_update_layout(lv_screen_active());
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    return (lv_point_t){(a.x1+a.x2)/2, (a.y1+a.y2)/2};
}

static void press(const char *text)
{
    lv_obj_t *b = button(text);
    if (!b) fprintf(stderr, "Missing button '%s'\n", text);
    assert(b);
    lv_point_t point = center(b);
    tap(point.x, point.y);
}

static const char *picker_heading(void)
{
    lv_obj_t *title = lv_obj_get_child(lv_screen_active(), 0);
    assert(lv_obj_check_type(title, &lv_label_class));
    return lv_label_get_text(title);
}

// Follow the rendered prefix after each tap; a shared continuation can span
// several letters or a space. An excluded word may diverge partway through it.
static bool reach_suggestion(const char *name)
{
    size_t length = 0;
    while (!button(name) && name[length]) {
        char key[2] = {(char)toupper((unsigned char)name[length]), 0};
        const char *key_label = key[0] == ' ' ? "Space" : key;
        if (!button(key_label)) return false;
        press(key_label);
        const char *prefix = picker_heading();
        size_t next = strlen(prefix);
        assert(next > length);
        if (strncasecmp(prefix, name, next)) return false;
        length = next;
    }
    return button(name) != NULL;
}

static void select_suggestion(const char *name)
{
    assert(reach_suggestion(name));
    press(name);
}

static void assert_unavailable(const char *name)
{
    assert(!button("Custom") && !reach_suggestion(name));
    press("Cancel");
}

static void reboot_with_side(bool pressed)
{
    lv_deinit();
    side_button = (side_button_t){0};
    touching = false;
    key_level = !pressed;
    lv_init();
    app_main();
    assert(!adapter_locked);
    step(100);
}

static void reboot(void)
{
    reboot_with_side(false);
}

static void press_side(unsigned ms)
{
    key_level = 0;
    step(ms);
    key_level = 1;
    step(100);
}

static void shutdown_tap(const char *text)
{
    lv_obj_t *target = find_button(lv_layer_sys(), text);
    assert(target);
    lv_point_t point = center(target);
    tap(point.x, point.y);
}

static void test_shutdown_key(void)
{
    lv_obj_t *layer = lv_layer_sys();
    const char *hold = "Hold to power off", *release = "Release to power off";
    tracker_record_t original = tracker.active;
    // A boot press must clear before any new hold can count.
    shutdown_key_init();
    power_key_level = true;
    step(3400);
    assert(!label_on(layer, release));
    power_key_level = false;
    step(100);
    assert(!shutdown_requests);

    power_key_level = true;
    step(900);
    assert(!label_on(layer, hold));
    step(1120);
    lv_obj_t *label = label_on(layer, hold);
    assert(label);
    lv_obj_t *bar = lv_obj_get_child_by_type(lv_obj_get_parent(label), 0, &lv_bar_class);
    assert(bar && lv_bar_get_value(bar) >= 47 && lv_bar_get_value(bar) <= 53);
    screenshot("shutdown-hold.ppm");
    step(950);
    power_key_level = false;
    step(100); // Debounce crosses three seconds, but release was early.
    assert(!shutdown_requests && !label_on(layer, hold) && !label_on(layer, release));

    // Standalone shutdown has no group action. Cancel consumes the
    // physical release even if the user holds PWR longer afterwards.
    power_key_level = true;
    step(3100);
    assert(!find_button(layer, "Shut Down All"));
    shutdown_tap("Cancel");
    step(700);
    power_key_level = false;
    step(100);
    assert(!shutdown_key_active() && !shutdown_requests);

    power_ack = true;
    power_key_level = true;
    step(3100);
    assert(label_on(layer, release) && !shutdown_requests);
    screenshot("shutdown-release.ppm");
    power_key_level = false;
    step(20);
    power_key_level = true;
    step(80);
    assert(!shutdown_requests);
    power_key_level = false;
    step(100);
    assert(shutdown_requests == 1 && label_on(layer, "Powering off"));
    step(1050); // Simulated board stays on even after acknowledging.
    assert(label_on(layer, "Power off failed"));
    step(1900);
    assert(!label_on(layer, "Power off failed") && shutdown_requests == 1);

    update.view.busy = true;
    power_key_level = true;
    step(3100);
    assert(label_on(layer, "Finish updates and try again"));
    update.view.busy = false;
    power_key_level = false;
    step(100);
    assert(shutdown_requests == 1); // Clearing the blocker cannot rearm this press.

    power_key_level = true;
    step(3100);
    assert(label_on(layer, release));
    device_transfers()->uncertain = true; // A handoff becomes unsafe just before release.
    power_key_level = false;
    step(100);
    assert(shutdown_requests == 1 && label_on(layer, "Finish transfers and try again"));
    device_transfers()->uncertain = false;

    // Deferred updates may proceed on the next power-on. A failed write
    // must be visible and must never silently retry the command.
    update.view.state = UPDATE_DEFERRED;
    power_ack = false;
    power_key_level = true;
    step(3100);
    power_key_level = false;
    step(100);
    assert(shutdown_requests == 2 && label_on(layer, "Power off failed"));
    update.view.state = UPDATE_IDLE;
    step(1900);
    assert(shutdown_requests == 2 && !label_on(layer, "Power off failed"));
    assert(lv_screen_active() == play_screen && !memcmp(&original, &tracker.active, sizeof(original)));
}

static void exercise_key_without_touch(void)
{
    assert(!adapter_locked && !lv_indev_get_next(NULL));
    step(100);
    assert(last_flushed_screen == play_screen);
    press_side(150);
    assert(last_flushed_screen == quick_screen && button("Cancel"));
}

enum { QUANTITY, ABILITIES, STATS, SECTION_COUNT };

static lv_obj_t *panel(unsigned index)
{
    lv_obj_update_layout(play_screen);
    assert(lv_screen_active() == play_screen && index < lv_obj_get_child_count(play_screen));
    return lv_obj_get_child(play_screen, index);
}

static void assert_inside_display(lv_obj_t *obj)
{
    lv_obj_update_layout(play_screen);
    lv_area_t bounds;
    lv_obj_get_coords(obj, &bounds);
    // The 2.16-inch panel is a rounded square. Use a conservative corner
    // radius for verifying every corner of each rectangular touch/label box.
    const int radius = 66;
    const int far_center = MTG_SCREEN_SIZE - 1 - radius;
    int x[] = {bounds.x1, bounds.x2};
    int y[] = {bounds.y1, bounds.y2};
    for (unsigned i = 0; i < 2; ++i) {
        for (unsigned j = 0; j < 2; ++j) {
            assert(x[i] >= 0 && x[i] < MTG_SCREEN_SIZE && y[j] >= 0 && y[j] < MTG_SCREEN_SIZE);
            int dx = LV_MAX(0, LV_MAX(radius - x[i], x[i] - far_center));
            int dy = LV_MAX(0, LV_MAX(radius - y[j], y[j] - far_center));
            assert(dx * dx + dy * dy <= radius * radius);
        }
    }
}

static lv_obj_t *section_edit(unsigned index)
{
    return find_button(panel(index), LV_SYMBOL_EDIT);
}

// Menus, editors and overlays all share the same footer geometry.
static void assert_footer_edges(lv_obj_t *left, lv_obj_t *right)
{
    assert(left && right);
    lv_obj_update_layout(left);
    lv_area_t a, b;
    lv_obj_get_coords(left, &a);
    lv_obj_get_coords(right, &b);
    assert(a.x1 == MTG_PAGE_INSET && b.x2 == MTG_SCREEN_SIZE - 1 - MTG_PAGE_INSET);
    assert(a.y2 == MTG_SCREEN_SIZE - 1 - MTG_FOOTER_INSET && a.y2 == b.y2 && a.y1 == b.y1);
    assert(lv_area_get_height(&a) == MTG_ACTION_HEIGHT);
    assert(lv_obj_get_style_radius(left, 0) == MTG_ACTION_RADIUS);
    assert(lv_obj_get_style_radius(right, 0) == MTG_ACTION_RADIUS);
    if (left != right) {
        assert(b.x1 - a.x2 - 1 == MTG_ACTION_GAP);
        assert(lv_area_get_width(&a) == lv_area_get_width(&b));
    }
    assert_inside_display(left);
    assert_inside_display(right);
}

static void assert_footer_button(const char *text)
{
    lv_obj_t *action = button(text);
    assert(action);
    lv_obj_update_layout(lv_screen_active());
    lv_area_t bounds;
    lv_obj_get_coords(action, &bounds);
    assert(lv_obj_get_style_text_font(label_on(action, text), 0) == mtg_font_face(mtg_font_current(), MTG_ACTION_TEXT));
    if (lv_area_get_width(&bounds) == MTG_COUNT_WIDTH) {
        assert_footer_edges(action, action);
    } else {
        lv_obj_t *parent = lv_obj_get_parent(action), *other = NULL;
        for (unsigned i = 0; i < lv_obj_get_child_count(parent); ++i) {
            lv_obj_t *child = lv_obj_get_child(parent, i);
            if (child != action && lv_obj_check_type(child, &lv_button_class) &&
                lv_obj_get_y(child) == lv_obj_get_y(action)) other = child;
        }
        assert(other);
        if (bounds.x1 == MTG_PAGE_INSET) assert_footer_edges(action, other);
        else assert_footer_edges(other, action);
    }
    if (!strcmp(text, "Back") || !strcmp(text, "Cancel") || !strcmp(text, "Close") || !strcmp(text, "Done")) {
        mtg_palette_t palette = mtg_palette();
        assert(lv_color_eq(lv_obj_get_style_bg_color(action, 0), palette.surface));
        assert(lv_color_eq(lv_obj_get_style_text_color(label_on(action, text), 0), palette.text));
    }
}

static void press_edit(unsigned index)
{
    lv_obj_t *edit = section_edit(index);
    assert(edit);
    lv_point_t point = center(edit);
    tap(point.x, point.y);
}

static void assert_label_shown(lv_obj_t *parent, const char *text, bool shown)
{
    lv_obj_t *label = label_on(parent, text);
    assert((label && lv_obj_is_visible(label)) == shown);
}

// Sibling content must stay clear of the entire touch target, including
// text in horizontally scrolling labels or vertically scrolling marker lists.
static void assert_labels_clear(lv_obj_t *parent, lv_obj_t *edit, const lv_area_t *target)
{
    for (unsigned i = 0; i < lv_obj_get_child_count(parent); ++i) {
        lv_obj_t *child = lv_obj_get_child(parent, i);
        if (child == edit || !lv_obj_is_visible(child)) continue;
        if (lv_obj_check_type(child, &lv_label_class) && lv_label_get_text(child)[0]) {
            lv_area_t area;
            lv_obj_get_coords(child, &area);
            assert(area.x2 < target->x1 || area.x1 > target->x2 ||
                   area.y2 < target->y1 || area.y1 > target->y2);
        }
        assert_labels_clear(child, edit, target);
    }
}

static void hold_control(lv_obj_t *button)
{
    lv_point_t point = center(button);
    finger_down(point.x, point.y);
    step(500);
}

static void assert_edit_layout(unsigned index)
{
    lv_obj_t *section = panel(index);
    const char *symbols[] = {LV_SYMBOL_EDIT, MTG_SYMBOL_COUNTER};
    lv_obj_t *edit = section_edit(index);
    bool paired = index != QUANTITY && lv_obj_get_height(section) * 2 >= MTG_SCREEN_SIZE;
    assert(edit && !!find_button(section, MTG_SYMBOL_COUNTER) == paired);
    lv_point_t section_center = center(section);
    int offset = paired ? (MTG_EDIT_SIZE + MTG_SPACE_MD) / 2 : 0;
    for (unsigned i = 0; i < (paired ? 2u : 1u); ++i) {
        lv_obj_t *control = find_button(section, symbols[i]);
        int size = lv_obj_get_height(control);
        assert(size == lv_obj_get_width(control));
        assert(size == MTG_EDIT_SIZE);
        assert(lv_obj_get_style_radius(control, 0) >= size / 2);
        lv_area_t area, parent_bounds;
        lv_obj_get_coords(control, &area);
        lv_obj_get_coords(section, &parent_bounds);
        assert(area.y1 >= parent_bounds.y1 && area.y2 <= parent_bounds.y2);
        assert(MTG_SCREEN_SIZE - 1 - area.x2 == MTG_EDIT_INSET);
        assert_labels_clear(section, control, &area);
        lv_obj_t *icon = label_on(control, symbols[i]);
        assert(lv_color_eq(lv_obj_get_style_text_color(icon, 0), mtg_palette().title));
        lv_point_t badge = center(icon);
        assert(abs(badge.x - center(control).x) <= 1 && abs(badge.y - center(control).y) <= 1);
        assert(lv_indev_search_obj(play_screen, &badge) == control);
        assert_inside_display(control);
        assert(abs(center(control).y - section_center.y - (i ? offset : -offset)) <= 1);
        assert(lv_color_eq(lv_obj_get_style_border_color(control, 0), mtg_palette().title));
    }
    const char *titles[] = {"Name", "Abilities", "Power / Toughness"};
    lv_obj_t *title = label_on(section, titles[index]);
    if (title && lv_obj_is_visible(title))
        assert(lv_color_eq(mtg_palette().title, lv_obj_get_style_text_color(title, 0)));
}

static void assert_centered(lv_obj_t *section, const char *text)
{
    lv_obj_t *label = label_on(section, text);
    assert(label && lv_obj_is_visible(label));
    assert(abs(center(label).x - MTG_SCREEN_SIZE / 2) <= 1);
    assert(lv_obj_get_style_text_align(label, 0) == LV_TEXT_ALIGN_CENTER);
}

static void assert_compact_center(lv_obj_t *section, const char *text)
{
    assert_centered(section, text);
    lv_obj_t *label = label_on(section, text);
    assert(abs(center(label).y - center(section).y) <= 1);
    assert_inside_display(label);
}

static bool section_expanded(unsigned index)
{
    return lv_obj_get_height(panel(index)) * 2 >= MTG_SCREEN_SIZE;
}

static lv_obj_t *stat_total(void)
{
    // The total can match the base. The side values belong to their controls.
    return lv_obj_get_child_by_type(panel(STATS), -1, &lv_label_class);
}

static void assert_stats(int64_t power, int64_t toughness)
{
    const tracker_record_t *r = &tracker.active;
    assert(tracker_total_power(r) == power && tracker_total_toughness(r) == toughness);
    lv_obj_t *stats = panel(STATS);
    bool expanded = section_expanded(STATS);
    bool show_pair = expanded || power || toughness || r->base_power || r->base_toughness;
    char text[28];
    snprintf(text, sizeof(text), "%" PRId64 "/%" PRId64, power, toughness);
    lv_obj_t *total = stat_total();
    assert(lv_obj_is_visible(total));
    assert(!strcmp(lv_label_get_text(total), show_pair ? text : "Power / Toughness"));
    assert(lv_obj_get_style_text_align(total, 0) == LV_TEXT_ALIGN_CENTER);
    assert_label_shown(stats, "Power / Toughness", !show_pair);
    assert_label_shown(stats, "Base", false);
    assert_label_shown(stats, "Counter", false);
    if (expanded) {
        // Only the round controls reserve space while the flags are hidden.
        int available = lv_obj_get_x(section_edit(STATS));
        assert(abs(center(total).x - available / 2) <= MTG_SPACE_XS / 2);
        int content_midpoint = center(stats).y + (MTG_SPACE_XS - MTG_SPACE_MD) / 2;
        assert(abs(center(total).y - content_midpoint) <= 1);
        assert(lv_color_eq(lv_obj_get_style_text_color(total, 0), mtg_palette().accent));
    } else {
        assert(!find_button(stats, MTG_SYMBOL_COUNTER));
        assert_compact_center(stats, lv_label_get_text(total));
    }
}

static void assert_section_contents(void)
{
    const tracker_record_t *record = &tracker.active;
    bool named = record->mode != TRACK_UNNAMED;
    lv_obj_t *top = panel(QUANTITY);
    assert_label_shown(top, "Name", !named);
    if (named) assert_label_shown(top, record->name, true);
    bool expanded = section_expanded(QUANTITY);
    if (!named || (expanded && record->mode == TRACK_CREATURE)) assert_edit_layout(QUANTITY);
    else assert(!section_edit(QUANTITY));

    const char *name = named ? record->name : "Name";
    assert_centered(top, name);
    assert(lv_color_eq(lv_obj_get_style_text_color(label_on(top, name), 0), mtg_palette().title));
    char count[16];
    snprintf(count, sizeof(count), expanded ? "%" PRId32 : "×%" PRId32, record->quantity);
    bool show_count = expanded || record->quantity > 1 || (record->quantity == 1 && record->mode != TRACK_CREATURE);
    assert_label_shown(top, count, show_count);
    if (show_count)
        assert(lv_color_eq(lv_obj_get_style_text_color(label_on(top, count), 0), mtg_palette().accent));
    if (!expanded) {
        if (show_count) {
            assert_centered(top, count);
            int middle = (center(label_on(top, name)).y + center(label_on(top, count)).y) / 2;
            assert(abs(middle - center(top).y) <= 1);
        } else {
            assert_label_shown(top, "0", false);
            assert_compact_center(top, name);
        }
    }

    if (tracker_has_creature_sections(record)) {
        for (unsigned i = ABILITIES; i <= STATS; ++i) {
            lv_obj_t *divider = lv_obj_get_child(panel(i), 0);
            assert(lv_obj_get_height(divider) == 2);
            assert(lv_color_eq(lv_obj_get_style_bg_color(divider, 0), mtg_palette().accent));
        }
        assert_label_shown(panel(ABILITIES), "Abilities", !record->used);
        if (!record->used) {
            if (section_expanded(ABILITIES)) {
                lv_obj_t *title = label_on(panel(ABILITIES), "Abilities");
                int left = mtg_action_inset(MTG_SCREEN_SIZE);
                int right = lv_obj_get_x(section_edit(ABILITIES)) - MTG_EDIT_GAP;
                assert(abs(center(title).x - (left + right) / 2) <= 1);
                assert(lv_obj_get_style_text_align(title, 0) == LV_TEXT_ALIGN_CENTER);
            } else assert_compact_center(panel(ABILITIES), "Abilities");
        }
        assert_edit_layout(ABILITIES);
        assert_edit_layout(STATS);
        assert_stats(tracker_total_power(record), tracker_total_toughness(record));
    }
}

static lv_point_t panel_point(unsigned index, int percent_x, int percent_y)
{
    lv_area_t bounds;
    lv_obj_get_coords(panel(index), &bounds);
    return (lv_point_t){
        bounds.x1 + lv_area_get_width(&bounds) * percent_x / 100,
        bounds.y1 + lv_area_get_height(&bounds) * percent_y / 100
    };
}

static void tap_panel(unsigned index, int x, int y)
{
    lv_point_t point = panel_point(index, x, y);
    tap(point.x, point.y);
}

static void focus(unsigned index)
{
    if (lv_obj_get_height(panel(index)) * 2 >= MTG_SCREEN_SIZE) return;
    tracker_record_t before = tracker.active;
    tap_panel(index, 50, 50);
    assert(lv_obj_get_height(panel(index)) * 2 >= MTG_SCREEN_SIZE);
    assert(!memcmp(&before, &tracker.active, sizeof(before)));
    assert_section_contents();
}

typedef struct {
    const lv_font_t *font;
    lv_color_t color;
    lv_text_align_t alignment;
} title_style_t;

static title_style_t title_style(unsigned index)
{
    const char *titles[] = {"Name", "Abilities", "Power / Toughness"};
    lv_obj_t *label = label_on(panel(index), titles[index]);
    assert(label && lv_obj_is_visible(label));
    return (title_style_t){
        .font = lv_obj_get_style_text_font(label, 0),
        .color = lv_obj_get_style_text_color(label, 0),
        .alignment = lv_obj_get_style_text_align(label, 0)
    };
}

static void test_section_title_styles(void)
{
    title_style_t compact[SECTION_COUNT];
    focus(QUANTITY);
    title_style_t expanded = title_style(QUANTITY);
    assert(expanded.alignment == LV_TEXT_ALIGN_CENTER);
    for (unsigned i = 0; i < SECTION_COUNT; ++i) {
        focus(i);
        unsigned next = (i + 1) % SECTION_COUNT;
        compact[next] = title_style(next);
        if (i == ABILITIES) {
            title_style_t abilities = title_style(ABILITIES);
            assert(abilities.font == expanded.font && lv_color_eq(abilities.color, expanded.color));
            assert(abilities.alignment == expanded.alignment);
        }
    }
    for (unsigned i = 0; i < SECTION_COUNT; ++i) {
        assert(compact[i].font == compact[QUANTITY].font);
        assert(lv_color_eq(compact[i].color, compact[QUANTITY].color));
        assert(compact[i].alignment == LV_TEXT_ALIGN_CENTER);
    }
    focus(QUANTITY);
}

static void assert_fresh(void)
{
    assert(tracker_valid(&tracker.active) && tracker.active.mode == TRACK_UNNAMED);
    assert(!tracker.active.name[0] && !tracker.active.used && tracker.active.quantity == 0);
    assert(!tracker.active.base_power && !tracker.active.base_toughness);
    assert(!tracker.active.power_modifier && !tracker.active.toughness_modifier);
    assert(lv_obj_get_child_count(play_screen) == SECTION_COUNT);
    assert(lv_obj_get_height(panel(QUANTITY)) * 2 >= MTG_SCREEN_SIZE);
    assert_section_contents();
    assert_label_shown(panel(STATS), "0/0", false);
    assert(!button("Reset") && !button("Select"));
}

static void reset_tracker(void)
{
    press_side(180);
    assert_footer_button("Cancel");
    assert_footer_button("Reset");
    press("Reset");
    assert_fresh();
}

static void hold_panel(unsigned index, int x, int y, unsigned ms)
{
    lv_point_t point = panel_point(index, x, y);
    finger_down(point.x, point.y);
    step(ms);
    finger_up();
}

static void drag_panel(unsigned index, int percent_x, int start_y, int end_y, unsigned hold_ms)
{
    lv_point_t from = panel_point(index, percent_x, start_y);
    lv_point_t to = panel_point(index, percent_x, end_y);
    finger_down(from.x, from.y);
    finger_move(to.x, to.y);
    if (hold_ms) step(hold_ms);
    finger_up();
}

static const lv_font_t *quantity_font(int quantity)
{
    char text[16];
    snprintf(text, sizeof(text), "%d", quantity);
    lv_obj_t *value = label_on(panel(QUANTITY), text);
    assert(value && tracker.active.quantity == quantity);
    return lv_obj_get_style_text_font(value, 0);
}

static void assert_tabular_digits(const lv_font_t *font)
{
    lv_font_glyph_dsc_t zero;
    assert(lv_font_get_glyph_dsc(font, &zero, '0', 0) && !zero.is_placeholder);
    for (char digit = '1'; digit <= '9'; ++digit) {
        lv_font_glyph_dsc_t glyph;
        assert(lv_font_get_glyph_dsc(font, &glyph, digit, 0) && !glyph.is_placeholder);
        assert(glyph.adv_w == zero.adv_w && glyph.box_h == zero.box_h && glyph.ofs_y == zero.ofs_y);
    }
}

static void test_quantity(void)
{
    assert_fresh();
    screenshot("sections-unnamed.ppm");
    tap_panel(QUANTITY, 45, 72);
    const lv_font_t *single_digit = quantity_font(0);
    assert_tabular_digits(single_digit);
    for (int expected = 1; expected <= 9; ++expected) {
        tap_panel(QUANTITY, 38, 40);
        assert(quantity_font(expected) == single_digit);
    }
    tap_panel(QUANTITY, 38, 40);
    const lv_font_t *two_digits = quantity_font(10);
    assert(two_digits->line_height <= single_digit->line_height);
    for (int expected = 11; expected <= 20; ++expected) {
        tap_panel(QUANTITY, 38, 40);
        assert(quantity_font(expected) == two_digits);
    }
    hold_panel(QUANTITY, 45, 72, 1200);
    assert(tracker.active.quantity == 0); // Repeated tens stop at zero.
    hold_panel(QUANTITY, 38, 40, 700);
    assert(tracker.active.quantity == 10);
    drag_panel(QUANTITY, 50, 70, 40, 0);
    assert(tracker.active.quantity == 10);
    tap_panel(QUANTITY, 45, 72);
    assert(tracker.active.quantity == 9 && !tracker.active.power_modifier);
    reset_tracker();
}

// Deliver explicit board samples so the first release and the next press can
// be one input report apart, regardless of the host timer's polling phase.
static void traced_tap(lv_point_t start, int dx, int dy, unsigned dwell_ms)
{
    finger = start;
    touching = true;
    lv_indev_read(touch);
    step(dwell_ms);
    finger = (lv_point_t){start.x + dx, start.y + dy};
    lv_indev_read(touch);
    touching = false;
    lv_indev_read(touch);
}

static void test_section_edit_controls(void)
{
    assert_fresh();
    tap_panel(QUANTITY, 38, 40);
    assert(quantity_font(1));

    // Collapsed pencils keep their original behavior. Holding never reveals a flag.
    hold_control(section_edit(ABILITIES));
    step(250);
    assert_label_shown(panel(ABILITIES), "Base", false);
    finger_up();
    assert(section_expanded(QUANTITY) && !button("Cancel"));

    // Each collapsed pencil opens its own picker on the first tap.
    press_edit(ABILITIES);
    assert(label_on(play_screen, "Add ability") && button("Cancel"));
    press("Cancel");
    assert(section_expanded(ABILITIES) && !tracker.active.used);
    assert_section_contents();
    screenshot("sections-compact-name.ppm");

    press_edit(QUANTITY);
    assert(label_on(play_screen, "Choose name") && button("Cancel"));
    press("Cancel");
    assert(section_expanded(QUANTITY) && quantity_font(1));
    tap_panel(QUANTITY, 45, 72);
    assert(quantity_font(0));
    assert_section_contents();
    focus(STATS);
    press_edit(QUANTITY);
    assert(label_on(play_screen, "Choose name") && button("Cancel"));
    select_suggestion("Rabbit");
    assert(section_expanded(QUANTITY));
    assert_section_contents();

    // A confirmed zero-count creature keeps its name when the top collapses.
    press_edit(ABILITIES);
    assert(label_on(play_screen, "Add ability") && button("Cancel"));
    select_suggestion("Flying");
    assert(section_expanded(ABILITIES) && tracker.active.used == 1);
    assert_section_contents();
    assert_label_shown(panel(ABILITIES), "Flying", true);
    assert(lv_color_eq(lv_obj_get_style_border_color(button("Flying"), 0), mtg_palette().accent));
    assert(lv_color_eq(lv_obj_get_style_text_color(label_on(panel(ABILITIES), "Flying"), 0), mtg_palette().title));
    focus(STATS);
    assert_label_shown(panel(ABILITIES), "Flying", true);
    assert(lv_color_eq(lv_obj_get_style_text_color(label_on(panel(ABILITIES), "Flying"), 0), mtg_palette().title));
    assert_section_contents();

    focus(QUANTITY);
    tap_panel(QUANTITY, 38, 40);
    assert(quantity_font(1));
    focus(ABILITIES);
    assert_label_shown(panel(QUANTITY), "×1", false);
    assert_section_contents();
    focus(QUANTITY);
    tap_panel(QUANTITY, 38, 40);
    assert(quantity_font(2));
    focus(STATS);
    assert_label_shown(panel(QUANTITY), "×2", true);
    focus(QUANTITY);
    tap_panel(QUANTITY, 45, 72);
    assert(quantity_font(1));
    focus(ABILITIES);
    press("Flying");
    tap(240, 300);
    press("Remove");
    assert(!tracker.active.used);
    assert_section_contents();
    assert_label_shown(panel(ABILITIES), "Flying", false);
    press_edit(ABILITIES);
    select_suggestion("Legendary landwalk");
    // Repeated additions share one editable quantity, even for an ability-only entry.
    press_edit(ABILITIES);
    select_suggestion("Legendary landwalk");
    assert(tracker.active.used == 1);
    assert(tracker_find_marker(&tracker.active, "Legendary landwalk", MARK_ABILITY) == 0);
    press("Legendary landwalk ×2");
    assert(label_on(play_screen, "2") && !button("Remove ability"));
    screenshot("plain-ability.ppm");
    tap(240, 300);
    press("Save");
    assert_label_shown(panel(ABILITIES), "Legendary landwalk", true);
    assert_section_contents();
    focus(QUANTITY);
    assert_label_shown(panel(ABILITIES), "Legendary landwalk", true);
    assert_section_contents();
    screenshot("sections-long-ability.ppm");
    reset_tracker();
}

// Exercise the previews with real pointer timing, including release while
// the flag is still opening. Existing content must not move under a flag.
static void test_stat_flags(void)
{
    assert_fresh();
    assert(tracker_set_base_stats(&tracker.active, 2, 2));
    assert(tracker_shift_stats(&tracker.active, 100, 100));
    tracker_ui_refresh();
    focus(STATS);
    lv_obj_t *total = stat_total();
    lv_area_t before, during;
    lv_obj_get_coords(total, &before);
    lv_point_t icon = center(button(MTG_SYMBOL_COUNTER));
    finger_down(icon.x, icon.y);
    step(120);
    assert_label_shown(panel(STATS), "Counter", false);
    step(140);
    lv_obj_t *caption = label_on(panel(STATS), "Counter");
    assert(caption);
    lv_obj_t *flag = lv_obj_get_parent(caption);
    int opening_width = lv_obj_get_width(flag);
    finger_up();
    step(1000);
    assert_label_shown(panel(STATS), "Counter", true);
    assert(lv_obj_get_width(flag) > opening_width);
    assert_label_shown(panel(STATS), "+100/+100", true);
    lv_obj_get_coords(total, &during);
    assert(!memcmp(&before, &during, sizeof(before)));
    assert(center(button(MTG_SYMBOL_COUNTER)).x == icon.x);
    screenshot("stat-counter-flag.ppm");
    step(420);
    assert_stats(102, 102);
    assert_label_shown(panel(STATS), "+100/+100", false);

    hold_control(section_edit(STATS));
    step(1300);
    assert_label_shown(panel(STATS), "Base", true);
    assert_label_shown(panel(STATS), "2/2", true);
    assert(section_expanded(STATS));
    finger_up();
    step(900);
    assert_label_shown(panel(STATS), "Base", true);
    step(400);
    assert_stats(102, 102);
    // A fresh tap on the extension edits the displayed contribution. It
    // must never adjust the total underneath or apply the original hold.
    hold_control(button(MTG_SYMBOL_COUNTER));
    finger_up();
    lv_point_t value = center(label_on(panel(STATS), "+100/+100"));
    tap(value.x, value.y);
    assert(label_on(play_screen, "Stat counters") && label_on(play_screen, "+100/+100"));
    press("Back");
    assert_stats(102, 102);

    // Interrupting a preview must not leave a timer pointing at old widgets.
    hold_control(button(MTG_SYMBOL_COUNTER));
    press_side(1150);
    finger_up();
    press("Done");
    step(1300);
    assert_stats(102, 102);
    reset_tracker();
}

static void test_ability_flags(void)
{
    assert_fresh();
    assert(tracker_add_marker(&tracker.active, "Oil", MARK_COUNTER));
    assert(tracker_add_marker(&tracker.active, "Flying", MARK_ABILITY));
    assert(tracker_add_marker(&tracker.active, "Haste", MARK_ABILITY));
    assert(tracker_add_marker(&tracker.active, "Flying", MARK_COUNTER));
    tracker_ui_refresh();
    assert_label_shown(panel(ABILITIES), "Oil, Flying, Haste", true);
    focus(ABILITIES);
    lv_obj_t *base = label_on(panel(ABILITIES), "Flying");
    lv_obj_t *counter = label_on(panel(ABILITIES), PLAY_COUNTER_PREFIX "Flying");
    assert(base && counter);
    for (unsigned counters = 0; counters <= 1; ++counters) {
        hold_control(counters ? button(MTG_SYMBOL_COUNTER) : section_edit(ABILITIES));
        assert_label_shown(panel(ABILITIES), counters ? "Counter" : "Base", true);
        screenshot(counters ? "ability-counter-flag.ppm" : "ability-base-flag.ppm");
        assert(lv_color_eq(lv_obj_get_style_text_color(counters ? counter : base, 0), mtg_palette().action_ink));
        assert(!lv_color_eq(lv_obj_get_style_text_color(counters ? base : counter, 0), mtg_palette().action_ink));
        finger_up();
        step(1250);
        assert(lv_color_eq(lv_obj_get_style_text_color(base, 0), mtg_palette().title));
        assert(lv_color_eq(lv_obj_get_style_text_color(counter, 0), mtg_palette().title));
    }
    reset_tracker();
}

// End exactly on the last row of Name. Pausing there must neither hide
// before release nor start a repeated stat adjustment underneath the swipe.
static void swipe_name_away(lv_point_t start, unsigned pause_ms)
{
    tracker_record_t original = tracker.active;
    lv_area_t name;
    lv_obj_get_coords(panel(QUANTITY), &name);
    finger_down(start.x, start.y);
    finger_move(start.x, name.y2);
    step(pause_ms);
    assert(lv_obj_get_child_count(play_screen) == SECTION_COUNT);
    finger_up();
    assert(lv_obj_get_child_count(play_screen) == 2);
    assert(!label_on(play_screen, original.name[0] ? original.name : "Name"));
    assert(!memcmp(&original, &tracker.active, sizeof(original)));
    press_side(180);
    press("Show Name");
    assert(lv_obj_get_child_count(play_screen) == SECTION_COUNT && section_expanded(STATS));
    assert_section_contents();
}

static void test_hide_name(void)
{
    assert_fresh();
    press_edit(QUANTITY);
    assert_footer_button("None");
    press("G");
    assert(button("Erase") && !button("None"));
    press("Erase");
    step(LV_INDEV_DEF_DOUBLE_CLICK_TIME + 50);
    press("None");
    assert(lv_obj_get_child_count(play_screen) == 2 && !label_on(play_screen, "Name"));
    lv_obj_t *stats = lv_obj_get_child(play_screen, 1);
    assert(lv_obj_get_height(stats) > MTG_SCREEN_SIZE / 2 && label_on(stats, "0/0"));
    tap(140, center(stats).y - 40);
    assert(tracker.active.power_modifier == 1 && tracker.active.toughness_modifier == 1);
    screenshot("name-hidden.ppm");
    press_side(180);
    press("Show Name");
    assert(lv_obj_get_child_count(play_screen) == SECTION_COUNT);
    assert_stats(1, 1);

    // Both lower sections and their controls can start a close swipe.
    swipe_name_away(center(panel(ABILITIES)), 0);
    swipe_name_away(center(section_edit(ABILITIES)), 0);
    swipe_name_away(center(button(MTG_SYMBOL_COUNTER)), 0);
    swipe_name_away(panel_point(STATS, 25, 50), 1250);
    tracker_record_t original = tracker.active;
    focus(QUANTITY);
    lv_point_t start = center(section_edit(QUANTITY));
    hold_control(section_edit(QUANTITY));
    lv_obj_t *target = label_on(panel(QUANTITY), "×");
    assert(target && lv_obj_is_visible(target));
    lv_point_t end = center(target);
    assert(end.x < start.x && abs(end.y - start.y) <= 1);
    screenshot("name-close-flag.ppm");
    finger_move((start.x + end.x) / 2, start.y);
    assert(center(label_on(panel(QUANTITY), LV_SYMBOL_EDIT)).x < start.x);
    finger_up();
    step(300);
    assert(!button("None") && lv_obj_get_child_count(play_screen) == SECTION_COUNT);
    assert(center(section_edit(QUANTITY)).x == start.x);
    hold_control(section_edit(QUANTITY));
    finger_move(end.x, end.y);
    assert(lv_obj_get_child_count(play_screen) == SECTION_COUNT);
    finger_up();
    step(300);
    assert(lv_obj_get_child_count(play_screen) == 2 && !label_on(play_screen, "Name"));
    assert(!memcmp(&original, &tracker.active, sizeof(original)));
    press_side(180);
    press("Show Name");
    assert(!memcmp(&original, &tracker.active, sizeof(original)));

    // Choosing a name removes both shortcuts. A swipe from stats keeps
    // its ordinary adjustment even when it ends on the Name row.
    press_edit(QUANTITY);
    select_suggestion("Merfolk");
    tap_panel(QUANTITY, 40, 35);
    press_edit(ABILITIES);
    select_suggestion("Flying");
    original = tracker.active;
    assert(!section_edit(QUANTITY));
    focus(STATS);
    int y = center(panel(QUANTITY)).y;
    swipe(120, center(panel(ABILITIES)).y, 120, y);
    assert_label_shown(panel(QUANTITY), "Merfolk", true);
    assert(!memcmp(&original, &tracker.active, sizeof(original)));
    lv_point_t stat = panel_point(STATS, 25, 50);
    swipe(stat.x, stat.y, stat.x, y);
    assert(tracker.active.power_modifier == original.power_modifier + 1);
    swipe(stat.x, stat.y, stat.x, stat.y + 45);
    assert_label_shown(panel(QUANTITY), "Merfolk", true);
    assert(!memcmp(&original, &tracker.active, sizeof(original)));

    focus(QUANTITY);
    start = center(section_edit(QUANTITY));
    hold_control(section_edit(QUANTITY));
    assert(!label_on(panel(QUANTITY), "×") && !label_on(panel(QUANTITY), "Base"));
    finger_up();
    assert(!button("None"));
    hold_control(section_edit(QUANTITY));
    finger_move(end.x, end.y);
    assert(center(section_edit(QUANTITY)).x == start.x);
    finger_up();
    assert_label_shown(panel(QUANTITY), "Merfolk", true);
    assert(!memcmp(&original, &tracker.active, sizeof(original)));

    // Renaming preserves the current stats and markers. The creature picker
    // cannot turn it into a noncreature and discard that information.
    press_edit(QUANTITY);
    assert(!reach_suggestion("Treasure"));
    press("Cancel");
    press_edit(QUANTITY);
    select_suggestion("Rabbit");
    assert(!strcmp(tracker.active.name, "Rabbit"));
    press_edit(QUANTITY);
    select_suggestion("Merfolk");
    assert(!memcmp(&original, &tracker.active, sizeof(original)));

    // A named creature can also use None. Restoring a preset reveals its name.
    press_edit(QUANTITY);
    press("None");
    press_side(180);
    press("0/0 Merfolk");
    press("Replace");
    assert_label_shown(panel(QUANTITY), "Merfolk", true);
    press_edit(QUANTITY);
    press("None");
    reset_tracker();
}

static void test_collapsed_abilities(void)
{
    assert_fresh();
    press_edit(ABILITIES);
    select_suggestion("Ward");
    tap(240, 140);
    tap(240, 140);
    press("Add");
    assert(button("Ward 3"));
    press_edit(ABILITIES);
    select_suggestion("Ward");
    press("No number");
    assert(button("Ward"));

    tracker_record_t *r = &tracker.active;
    assert(tracker_add_counters(r, "Hexproof", 3));
    assert(tracker_add_numbered_ability(r, "Ward", 4));
    assert(tracker_add_numbered_ability(r, "Ward", 3));
    assert(tracker_add_marker(r, "Hexproof", MARK_ABILITY));
    assert(tracker_add_counters(r, "Shield", 2));
    assert(tracker_add_counters(r, "Stun", 3));
    assert(tracker_add_marker(r, "Prowess", MARK_ABILITY));
    assert(tracker_add_marker(r, "Prowess", MARK_ABILITY));
    tracker_record_t original = *r;
    focus(STATS);
    assert_label_shown(panel(ABILITIES),
        "Ward 3 ×2, Ward, Hexproof, Ward 4, Shield ×2, Stun ×3, Prowess ×2", true);
    screenshot("collapsed-abilities.ppm");
    assert(!memcmp(&original, r, sizeof(original)));
    focus(ABILITIES);
    assert(button(PLAY_COUNTER_PREFIX "Hexproof ×3") && button("Hexproof"));
    assert(button("Ward 3") && button("Ward 4") && button("Ward"));

    // A combined triggered ability can exceed the per-slot limit.
    *r = (tracker_record_t){0};
    assert(tracker_add_marker(r, "Exalted", MARK_ABILITY));
    assert(tracker_set_marker_value(r, 0, UINT16_MAX));
    assert(tracker_add_counters(r, "Exalted", UINT16_MAX));
    focus(STATS);
    assert_label_shown(panel(ABILITIES), "Exalted ×131070", true);
    reset_tracker();
}

static void test_full_ability_summary(void)
{
    assert_fresh();
    const char separator[] = ", ";
    const char suffix[] = " ×65535";
    char expected[PLAY_MARKER_SUMMARY_SIZE] = "";
    for (unsigned i = 0; i < TRACKER_MARKERS; ++i) {
        char name[TRACKER_NAME_SIZE];
        memset(name, 'a' + i, sizeof(name) - 1);
        name[sizeof(name) - 1] = '\0';
        assert(tracker_add_marker(&tracker.active, name, MARK_COUNTER));
        tracker.active.markers[i].amount = UINT16_MAX;
        if (i) strcat(expected, separator);
        strcat(expected, name);
        strcat(expected, suffix);
    }
    assert(strlen(expected) == sizeof(expected) - 1);
    focus(STATS);
    assert_label_shown(panel(ABILITIES), expected, true);
    press_edit(ABILITIES);
    select_suggestion("Absorb");
    press("Add");
    assert(label_on(play_screen, "Marker limit reached") && tracker.active.used == TRACKER_MARKERS);
    assert_footer_button("Close");
    screenshot("search-error.ppm");
    press("Close");
    press("Cancel");
    focus(STATS);
    assert_label_shown(panel(ABILITIES), expected, true);
    reset_tracker();
}

static void assert_editor_actions(bool changed, bool remove)
{
    const char *leave = changed ? "Cancel" : "Back";
    const char *action = remove ? "Remove" : "Save";
    assert_footer_button(leave);
    assert_footer_button(action);
    assert(!button(changed ? "Back" : "Cancel") && !button(remove ? "Save" : "Remove"));
    assert(center(button(leave)).x < center(button(action)).x);
    assert(lv_obj_has_state(button(action), LV_STATE_DISABLED) == (!changed && !remove));
}

static void test_base_stats_editor(void)
{
    assert_fresh();
    // Both contacts can arrive before the next rendered frame. Hit testing
    // must use the new footer's position as soon as the pencil opens it.
    lv_point_t pencil = center(section_edit(STATS));
    traced_tap(pencil, 0, 0, 0);
    assert(button("Back"));
    int footer_midpoint = mtg_action_y(play_screen, 0) + MTG_ACTION_HEIGHT / 2;
    traced_tap((lv_point_t){MTG_SCREEN_SIZE / 4, footer_midpoint}, 0, 0, 0);
    assert(!button("Back"));
    press_edit(STATS);
    lv_obj_t *heading = label_on(play_screen, "Base stats");
    assert(heading && label_on(play_screen, "0/0"));
    assert(lv_color_eq(lv_obj_get_style_text_color(heading, 0), mtg_palette().title));
    assert(lv_obj_get_style_text_font(heading, 0) == mtg_font_face(mtg_font_current(), MTG_TEXT_TITLE));
    assert(lv_color_eq(lv_obj_get_style_text_color(label_on(play_screen, "0/0"), 0), mtg_palette().accent));
    assert_editor_actions(false, false);
    lv_obj_t *leave = button("Back"), *confirm = button("Save");
    lv_point_t confirm_at = center(confirm);
    tap(confirm_at.x, confirm_at.y);
    assert_editor_actions(false, false);

    // The title and the visible space between footer actions both adjust.
    lv_point_t title = center(heading);
    tap(title.x, title.y);
    assert(label_on(play_screen, "1/1"));
    int mid = MTG_SCREEN_SIZE / 2;
    tap(mid, footer_midpoint);
    assert(label_on(play_screen, "0/0"));
    // The unpainted corner of a rounded button is also open space.
    lv_area_t face;
    lv_obj_get_coords(confirm, &face);
    tap(face.x1, face.y1);
    assert(label_on(play_screen, "-1/-1"));
    tap(mid, 0);
    assert(label_on(play_screen, "0/0"));
    tap(mid, 0);
    assert(label_on(play_screen, "1/1"));
    tap(mid, MTG_SCREEN_SIZE - 1);
    assert(label_on(play_screen, "0/0"));

    tap(mid, mid - 1);
    assert(label_on(play_screen, "1/1"));
    assert_editor_actions(true, false);
    assert(button("Cancel") == leave && button("Save") == confirm);
    tap(mid, mid);
    assert(label_on(play_screen, "0/0"));
    assert_editor_actions(false, false);
    swipe(mid - 1, 300, mid - 1, 140);
    swipe(mid, title.y, mid, 300);
    assert(label_on(play_screen, "1/-1"));
    finger_down(140, 300);
    step(700);
    finger_up();
    assert(label_on(play_screen, "-9/-11"));
    finger_down(340, 140);
    step(1200);
    finger_up();
    assert(label_on(play_screen, "11/9"));
    // A slide that starts left of center still adjusts power while held
    // over Save. Releasing there must leave the draft open.
    finger_down(mid - 1, title.y);
    finger_move(confirm_at.x, confirm_at.y);
    step(700);
    finger_up();
    assert(label_on(play_screen, "1/9") && button("Save"));
    finger_down(340, 300);
    finger_move(340, 140);
    step(700);
    finger_up();
    assert(label_on(play_screen, "1/19"));
    swipe(340, 200, 120, 200);
    assert(lv_screen_active() == play_screen && label_on(play_screen, "1/19"));
    lv_point_t cancel = center(button("Cancel"));
    lv_point_t save = center(button("Save"));
    swipe(cancel.x, cancel.y, save.x, save.y);
    assert(label_on(play_screen, "Base stats") && label_on(play_screen, "1/19"));
    press_side(1150);
    press("Done");
    assert(label_on(play_screen, "1/19"));
    assert(tracker.active.base_power == 0 && tracker.active.base_toughness == 0);
    // A finger landing on the lower edge may roll a few pixels farther down
    // before lift. The original action should still receive the tap.
    lv_area_t cancel_bounds;
    lv_obj_get_coords(button("Cancel"), &cancel_bounds);
    traced_tap((lv_point_t){cancel.x, cancel_bounds.y2 - 1}, 0, 5, 30);
    assert(section_expanded(STATS));
    assert_stats(0, 0);
    const lv_font_t *single_pair_font = lv_obj_get_style_text_font(stat_total(), 0);

    // Save immediately after editing, with the same slight release drift.
    press_edit(STATS);
    traced_tap((lv_point_t){140, 140}, 0, 0, 0);
    lv_area_t save_bounds;
    lv_obj_get_coords(button("Save"), &save_bounds);
    traced_tap((lv_point_t){save.x, save_bounds.y2 - 1}, 0, 5, 0);
    assert(section_expanded(STATS));
    assert_stats(1, 1);
    assert(lv_obj_get_style_text_font(stat_total(), 0) == single_pair_font);
    // A held adjustment can pass through zero modifiers and continue on the
    // original panel without losing the repeat gesture.
    hold_panel(STATS, 40, 35, 700);
    assert_stats(11, 11);
    lv_point_t decrement = panel_point(STATS, 40, 72);
    finger_down(decrement.x, decrement.y);
    step(700);
    assert_stats(1, 1);
    step(500);
    assert_stats(-9, -9);
    finger_up();
    reset_tracker();
    focus(STATS);

    mtg_theme_id_t previous_theme = mtg_theme_current();
    mtg_theme_id_t bant = mtg_theme_family_at(MTG_FAMILY_TRIOS, 0);
    assert(!strcmp(mtg_theme_name(bant), "Bant") && device_settings_save_theme(bant));
    tap_panel(STATS, 40, 35);
    tap_panel(STATS, 40, 35);
    assert_stats(2, 2);
    press_edit(STATS);
    assert(label_on(play_screen, "0/0"));
    screenshot("base-pair-editor.ppm");
    tap(240, 140);
    press("Save");
    assert(tracker.active.base_power == 1 && tracker.active.base_toughness == 1);
    assert(tracker.active.power_modifier == 2 && tracker.active.toughness_modifier == 2);
    assert_stats(3, 3);
    screenshot("sections-base-and-counters.ppm");

    focus(QUANTITY);
    assert_stats(3, 3);
    assert_label_shown(panel(STATS), "+2/+2", false);
    press_edit(STATS);
    assert(label_on(play_screen, "1/1"));
    swipe(340, 140, 340, 300);
    press_side(180);
    press("Cancel");
    assert(label_on(play_screen, "Base stats") && label_on(play_screen, "1/0"));
    press("Save");
    assert_stats(3, 2);
    tap_panel(STATS, 40, 72);
    tap_panel(STATS, 40, 72);
    drag_panel(STATS, 20, 38, 65, 0);
    assert_stats(0, 0);
    hold_control(button(MTG_SYMBOL_COUNTER));
    assert_label_shown(panel(STATS), "-1/+0", true);
    finger_up();
    step(1250);
    focus(ABILITIES);
    assert_stats(0, 0);
    assert_label_shown(panel(STATS), "0/0", true);
    press_edit(STATS);
    swipe(140, 140, 140, 300);
    swipe(340, 300, 340, 140);
    press("Save");
    assert_stats(-1, 1);
    hold_control(section_edit(STATS));
    assert_label_shown(panel(STATS), "0/1", true);
    finger_up();
    step(1250);
    press_edit(STATS);
    swipe(340, 140, 340, 300);
    press("Save");
    assert(tracker.active.base_power == 0 && tracker.active.base_toughness == 0);
    assert_stats(-1, 0);
    assert(device_settings_save_theme(previous_theme));
    reset_tracker();
}

static void test_stat_counter_editor(void)
{
    assert_fresh();
    press_edit(QUANTITY);
    select_suggestion("Merfolk");
    focus(STATS);
    // The tracker still splits each section locally. This tap is below
    // screen center but above the midpoint of the expanded stats section.
    lv_point_t upper = panel_point(STATS, 40, 35);
    assert(upper.y > MTG_SCREEN_SIZE / 2);
    tap(upper.x, upper.y);
    assert_stats(1, 1); // A 0/0 base with +1/+1 must expose both values.
    screenshot("sections-zero-base-counter.ppm");

    // The swipe split follows the large pair, including the part of the
    // toughness digit that now lies left of the screen midpoint.
    lv_point_t middle = center(stat_total());
    int x = (middle.x + MTG_SCREEN_SIZE / 2) / 2;
    assert(x > middle.x && x < MTG_SCREEN_SIZE / 2);
    swipe(x, middle.y + 36, x, middle.y - 36);
    assert_stats(1, 2);

    press(MTG_SYMBOL_COUNTER);
    assert(label_on(play_screen, "Stat counters") && label_on(play_screen, "+1/+2"));
    assert_editor_actions(false, false);
    tap(240, 290);
    assert(label_on(play_screen, "+0/+1"));
    assert_editor_actions(true, false);
    press("Cancel");
    assert_stats(1, 2);

    lv_point_t icon = center(label_on(panel(STATS), MTG_SYMBOL_COUNTER));
    tap(icon.x, icon.y);
    lv_obj_t *heading = label_on(play_screen, "Stat counters");
    assert(heading);
    lv_point_t title = center(heading);
    swipe(MTG_SCREEN_SIZE / 2 - 1, title.y, MTG_SCREEN_SIZE / 2 - 1, 300);
    assert(label_on(play_screen, "+0/+2"));
    finger_down(240, 290);
    step(700);
    finger_up();
    assert(label_on(play_screen, "-10/-8"));
    assert(tracker.active.power_modifier == 1 && tracker.active.toughness_modifier == 2);
    screenshot("stat-counter-editor.ppm");
    press("Save");
    assert(!tracker.active.base_power && !tracker.active.base_toughness);
    assert_stats(-10, -8);

    hold_control(button(MTG_SYMBOL_COUNTER));
    assert_label_shown(panel(STATS), "-10/-8", true);
    finger_up();
    step(1250);
    assert_label_shown(panel(STATS), "Counter", false);
    press(MTG_SYMBOL_COUNTER);
    assert_editor_actions(false, false);
    press("Back");
    // A collapsed pencil still opens the editor. Expand to add counters.
    press_edit(ABILITIES);
    assert(label_on(play_screen, "Add ability"));
    press("Cancel");
    focus(ABILITIES);
    press(MTG_SYMBOL_COUNTER);
    assert(label_on(play_screen, "Add counter"));
    press("Cancel");
    reset_tracker();
}

static void test_numbered_abilities(void)
{
    assert_fresh();
    press_edit(ABILITIES);
    select_suggestion("Absorb");
    assert(label_on(play_screen, "1") && !button("No number"));
    assert_footer_button("Cancel");
    assert_footer_button("Add");
    assert(!button("+") && !button("-"));
    tap(240, 300);
    assert(label_on(play_screen, "1")); // A new ability cannot start removed.
    tap(240, 140);
    assert(label_on(play_screen, "2") && tracker.active.used == 0);
    screenshot("ability-number-picker.ppm");
    press_side(1150);
    assert(lv_screen_active() == settings_screen);
    press("Done");
    assert(label_on(play_screen, "2") && button("Add"));
    press("Cancel");
    assert(button("Absorb") && !tracker.active.used);
    press("Absorb");
    assert(label_on(play_screen, "1"));
    tap(240, 140);
    press("Add");
    assert(button("Absorb 2") && section_expanded(ABILITIES));

    press_edit(ABILITIES);
    select_suggestion("Absorb");
    press("Add");
    focus(STATS);
    assert_label_shown(panel(ABILITIES), "Absorb 2, Absorb 1", true);
    focus(ABILITIES);
    press("Absorb 1");
    assert_editor_actions(false, false);
    assert(!button("Edit number") && !button("Remove ability"));
    screenshot("numbered-ability-menu.ppm");
    tap(240, 300);
    assert_editor_actions(true, true);
    press("Cancel");
    assert(button("Absorb 1") && tracker.active.used == 2);
    press("Absorb 1");
    tap(240, 300);
    assert(label_on(play_screen, "0"));
    press("Remove");
    assert(!button("Absorb 0") && !button("Absorb 1"));
    assert(button("Absorb 2") && tracker.active.used == 1);

    press_edit(QUANTITY);
    select_suggestion("Rabbit");
    press_edit(ABILITIES);
    select_suggestion("Annihilator");
    assert(label_on(play_screen, "1") && button("Add"));
    press("Add");
    assert(button("Annihilator 1"));
    press_edit(ABILITIES);
    select_suggestion("Vanishing");
    screenshot("optional-ability.ppm");
    // The extra button shifts the visible number, but never the tap split.
    int mid = MTG_SCREEN_SIZE / 2;
    tap(mid, mid - 1);
    assert(label_on(play_screen, "2"));
    tap(mid, mid);
    assert(label_on(play_screen, "1"));
    press("No number");
    assert(button("Vanishing"));
    press_edit(ABILITIES);
    select_suggestion("Vanishing");
    press("Add");
    focus(STATS);
    assert_label_shown(panel(ABILITIES), "Absorb 2, Annihilator 1, Vanishing, Vanishing 1", true);
    press_edit(ABILITIES);
    select_suggestion("Absorb");
    reset_tracker();
}

static void assert_solid_section_fills(unsigned focused)
{
    mtg_palette_t p = mtg_palette();
    uint16_t active = lv_color_to_u16(p.focused);
    uint16_t compact = lv_color_to_u16(p.background);
    assert(active != compact);
    lv_refr_now(display);
    for (unsigned i = 0; i < SECTION_COUNT; ++i) {
        lv_area_t area;
        lv_obj_get_coords(panel(i), &area);
        uint16_t expected = i == focused ? active : compact;
        // Both outer margins stay solid, including the formerly faded edges.
        for (int y = area.y1 + MTG_LINE_WIDTH; y <= area.y2; ++y) {
            const uint16_t *row = framebuffer + y * MTG_SCREEN_SIZE;
            for (int x = 0; x < MTG_SPACE_XS; ++x) {
                assert(row[area.x1 + x] == expected);
                assert(row[area.x2 - x] == expected);
            }
        }
    }
}

static void test_section_activation(void)
{
    assert_fresh();
    assert_solid_section_fills(QUANTITY);
    // A live theme change must cover the entire panel.
    mtg_theme_id_t saved = mtg_theme_current();
    mtg_theme_select(MTG_THEME_BLACKOUT_LOTUS);
    assert_solid_section_fills(QUANTITY);
    mtg_theme_select(saved);
    assert_solid_section_fills(QUANTITY);
    lv_point_t title = center(label_on(panel(STATS), "Power / Toughness"));
    traced_tap(title, 16, 1, 40);
    assert(lv_obj_get_height(panel(STATS)) * 2 >= MTG_SCREEN_SIZE);
    assert_stats(0, 0);
    assert_solid_section_fills(STATS);

    // A second touch in the same physical spot now edits the expanded section.
    traced_tap(title, 0, 0, 30);
    assert_stats(-1, -1);
    lv_area_t middle;
    lv_obj_get_coords(panel(ABILITIES), &middle);
    lv_point_t edge = {(middle.x1 + middle.x2) / 2, middle.y1 + 1};
    // A thumb landing by the divider can drift into the neighboring section.
    traced_tap(edge, 0, -18, 510);
    assert(lv_obj_get_height(panel(ABILITIES)) * 2 >= MTG_SCREEN_SIZE);
    assert(section_edit(ABILITIES) && !button("Cancel"));
    assert_solid_section_fills(ABILITIES);
    assert_stats(-1, -1);

    assert_section_contents();
    lv_point_t placeholder = center(label_on(panel(QUANTITY), "Name"));
    traced_tap(placeholder, -23, 1, 40);
    assert(lv_obj_get_height(panel(QUANTITY)) * 2 >= MTG_SCREEN_SIZE);
    assert(quantity_font(0));
    traced_tap(panel_point(QUANTITY, 38, 40), 0, 0, 30);
    assert(quantity_font(1));
    reset_tracker();
}

static void assert_drag_focus(lv_point_t from, int dx, int dy, unsigned hold_ms, unsigned expected)
{
    tracker_record_t before = tracker.active;
    finger_down(from.x, from.y);
    finger_move(from.x + dx, from.y + dy);
    step(hold_ms);
    finger_up();
    if (dx) step(200); // Allow a partial horizontal reveal to settle.
    assert(!button("Cancel") && section_expanded(expected));
    assert(!memcmp(&before, &tracker.active, sizeof(before)));
    assert_section_contents();
}

static void test_section_swipes(void)
{
    assert_fresh();
    // An inactive swipe at the first section cannot wrap to the last section.
    assert_drag_focus(center(section_edit(ABILITIES)), 0, 70, 0, QUANTITY);

    // Crossing two dividers and holding is still one step from current focus.
    assert_drag_focus(panel_point(STATS, 50, 50), 0, -270, 1450, ABILITIES);
    // Pause the short diagonal drag so it cannot flick over to Transfers.
    assert_drag_focus(panel_point(STATS, 30, 50), 110, -42, 180, ABILITIES);
    assert_drag_focus(panel_point(STATS, 30, 50), 0, 0, 750, ABILITIES);
    assert_drag_focus(center(section_edit(QUANTITY)), 0, -39, 0, STATS);
    focus(ABILITIES);
    // Entering Name with Abilities expanded still advances to Stats.
    lv_point_t from = center(panel(STATS));
    assert_drag_focus(from, 0, center(panel(QUANTITY)).y - from.y, 0, STATS);
    assert_stats(0, 0);
    assert_drag_focus(center(section_edit(QUANTITY)), 0, -39, 0, STATS);
    assert_drag_focus(center(section_edit(ABILITIES)), 0, -39, 0, STATS);

    // Passing through Name and releasing one pixel below it is still a
    // normal power swipe. Only the release position can dismiss Name.
    lv_point_t start = panel_point(STATS, 20, 8);
    lv_area_t name;
    lv_obj_get_coords(panel(QUANTITY), &name);
    finger_down(start.x, start.y);
    finger_move(start.x, name.y2 - 20);
    finger_move(start.x, name.y2 + 1);
    finger_up();
    assert(section_expanded(STATS));
    assert_stats(1, 0);

    // Once a stat adjustment has repeated, the gesture belongs to Stats.
    finger_down(start.x, start.y);
    finger_move(start.x, start.y - 65);
    step(650);
    assert_stats(11, 0);
    finger_move(start.x, name.y2);
    finger_up();
    assert(lv_obj_get_child_count(play_screen) == SECTION_COUNT);
    assert_stats(11, 0);

    // Swipe down twice, starting on the non-adjacent section each time.
    assert_drag_focus(center(section_edit(QUANTITY)), 0, 252, 0, ABILITIES);
    assert_drag_focus(panel_point(STATS, 50, 35), 0, 48, 0, QUANTITY);
    assert_stats(11, 0);
    reset_tracker();
}

static void empty_section(const section_view_t *view)
{
    (void)view;
}

static size_t selected_section;

static void capture_section(lv_event_t *event)
{
    selected_section = (uintptr_t)lv_event_get_user_data(event);
}

static void test_hidden_section_navigation(void)
{
    // Use holes on both sides of the active item. Each swipe starts on the
    // opposite panel from its destination, so a plain tap cannot pass.
    const section_item_t items[] = {
        {true, empty_section}, {false, NULL}, {true, empty_section}, {false, NULL}, {true, empty_section}
    };
    lv_obj_t *test = mtg_screen_create();
    lv_screen_load(test);
    section_stack_draw(test, items, sizeof(items) / sizeof(*items), 2, capture_section);
    assert(lv_obj_get_child_count(test) == 3);
    lv_point_t first = center(lv_obj_get_child(test, 0));
    lv_point_t last = center(lv_obj_get_child(test, 2));
    selected_section = SIZE_MAX;
    swipe(first.x, first.y, first.x, first.y - 38);
    assert(selected_section == 4);
    swipe(last.x, last.y, last.x, last.y + 38);
    assert(selected_section == 0);
    lv_screen_load(play_screen);
    lv_obj_delete(test);
}

static void assert_filtered_counters(void)
{
    const char *excluded[] = {"Treasure", "Acorn", "Acquired taste", "Arrow", "Art"};
    for (size_t i = 0; i < sizeof(excluded) / sizeof(*excluded); ++i) {
        if (i) press(MTG_SYMBOL_COUNTER);
        assert_unavailable(excluded[i]);
    }

    const char *included[] = {"Stun", "Shield"};
    for (size_t i = 0; i < sizeof(included) / sizeof(*included); ++i) {
        const char *name = included[i];
        press(MTG_SYMBOL_COUNTER);
        select_suggestion(name);
        int index = tracker_find_marker(&tracker.active, name, MARK_COUNTER);
        assert(index >= 0 && tracker.active.markers[index].amount == 1);
        char pill[32];
        snprintf(pill, sizeof(pill), PLAY_COUNTER_PREFIX "%s", name);
        assert_label_shown(panel(ABILITIES), pill, true);
        press(pill);
        assert_editor_actions(false, false);
        assert(!button("Add one") && !button("Remove one") && !button("Remove ability"));
        if (!strcmp(name, "Shield")) {
            screenshot("shield-editor.ppm");
            finger_down(240, 140);
            step(1200);
            finger_up();
            assert(label_on(play_screen, "21"));
            finger_down(240, 300);
            step(700);
            finger_up();
            assert(label_on(play_screen, "11") && tracker.active.markers[index].amount == 1);
            press("Cancel");
            press(pill);
        }
        tap(240, 300);
        assert(label_on(play_screen, "0") && label_on(play_screen, "Remove this entry?"));
        if (!strcmp(name, "Shield")) screenshot("shield-zero.ppm");
        press("Remove");
        assert(!button(pill));
        assert(tracker_find_marker(&tracker.active, name, MARK_COUNTER) < 0);
    }
}

static void test_paper_and_creature(void)
{
    assert_stats(0, 0);
    focus(STATS);
    assert_stats(0, 0);
    screenshot("sections-zero-stats.ppm");
    tap_panel(STATS, 40, 35);
    assert_stats(1, 1);
    tap_panel(STATS, 40, 70);
    assert_stats(0, 0);
    // One-sided edits must reveal both numbers, including either zero.
    drag_panel(STATS, 45, 63, 38, 0);
    assert_stats(0, 1);
    drag_panel(STATS, 45, 38, 65, 0);
    assert_stats(0, 0);
    hold_panel(STATS, 40, 70, 700);
    assert_stats(-10, -10);
    // Keep the same contact active across zero and the next repeat.
    hold_panel(STATS, 40, 35, 1200);
    assert_stats(10, 10);
    hold_panel(STATS, 40, 70, 700);
    assert_stats(0, 0);
    drag_panel(STATS, 20, 63, 38, 0);
    assert_stats(1, 0);
    drag_panel(STATS, 45, 38, 65, 0);
    assert_stats(1, -1);
    drag_panel(STATS, 20, 38, 65, 700);
    assert_stats(-9, -1);
    drag_panel(STATS, 45, 63, 38, 700);
    assert_stats(-9, 9);
    // The old drawer strip is part of P/T, including the bottom edge.
    swipe(240, 472, 240, 400);
    assert_stats(-9, 10);
    assert(!button("Reset") && !button("Select") && tracker.active.used == 0);
    focus(ABILITIES);
    assert(section_edit(ABILITIES));
    drag_panel(ABILITIES, 25, 80, 35, 0);
    hold_panel(ABILITIES, 20, 40, 1100);
    assert(section_edit(ABILITIES) && !button("Cancel"));
    tap_panel(ABILITIES, 20, 40);
    assert(label_on(play_screen, "Add counter"));
    assert(!button("+") && !button("+1/+1"));
    assert_filtered_counters();
    press_edit(ABILITIES);
    select_suggestion("Flying");
    assert(tracker.active.mode == TRACK_UNNAMED && tracker.active.used == 1);
    assert_section_contents();
    int flying = tracker_find_marker(&tracker.active, "Flying", MARK_ABILITY);
    assert(flying >= 0 && tracker.active.markers[flying].amount == 1);
    assert_label_shown(panel(ABILITIES), "Flying", true);
    press_edit(ABILITIES);
    select_suggestion("Flying");
    assert(tracker.active.markers[flying].amount == 2);
    assert_label_shown(panel(ABILITIES), "Flying ×2", true);
    assert(tracker.active.quantity == 0);
    screenshot("sections-abilities.ppm");
    focus(QUANTITY);
    assert_label_shown(panel(ABILITIES), "Flying", true);
    tap_panel(QUANTITY, 38, 40);
    press_edit(QUANTITY);
    select_suggestion("Rabbit");
    assert(!strcmp(tracker.active.name, "Rabbit") && tracker.active.mode == TRACK_CREATURE);
    assert(section_edit(QUANTITY) && !button("Rabbit") && tracker.active.quantity == 1);
    assert_section_contents();
    assert(lv_obj_get_child_count(play_screen) == SECTION_COUNT);
    assert_stats(-9, 10);
    assert(tracker.active.used == 1);
    assert_drag_focus(panel_point(STATS, 40, 50), 0, -90, 0, ABILITIES);
    press(MTG_SYMBOL_COUNTER);
    assert(!button("+") && !button("+1/+1"));
    assert_filtered_counters();
    press(MTG_SYMBOL_COUNTER);
    select_suggestion("Deathtouch");
    int counter = tracker_find_marker(&tracker.active, "Deathtouch", MARK_COUNTER);
    assert(counter >= 0 && tracker.active.markers[counter].amount == 1);
    assert(tracker_find_marker(&tracker.active, "Deathtouch", MARK_ABILITY) < 0);
    assert_label_shown(panel(ABILITIES), PLAY_COUNTER_PREFIX "Deathtouch", true);
    press(MTG_SYMBOL_COUNTER);
    select_suggestion("Deathtouch");
    assert(section_expanded(ABILITIES) && tracker.active.markers[counter].amount == 2);
    press(PLAY_COUNTER_PREFIX "Deathtouch ×2");
    assert_editor_actions(false, false);
    screenshot("counter-menu.ppm");
    tap(240, 140);
    press("Save");
    assert(tracker.active.markers[counter].amount == 3);
    press_edit(ABILITIES);
    select_suggestion("Deathtouch");
    focus(STATS);
    assert_label_shown(panel(ABILITIES), "Flying, Deathtouch", true);
    focus(ABILITIES);
    lv_obj_t *row = find_button(panel(ABILITIES), PLAY_COUNTER_PREFIX "Deathtouch ×3");
    assert(row && lv_obj_get_child_count(lv_obj_get_parent(row)) == 3);
    assert(find_button(lv_obj_get_parent(row), "Flying ×2"));
    assert_label_shown(panel(QUANTITY), "×1", false);
    screenshot("ability-and-counters.ppm");
    press(PLAY_COUNTER_PREFIX "Deathtouch ×3");
    assert(label_on(play_screen, "3"));
    for (unsigned i = 0; i < 3; ++i) tap(240, 300);
    press("Remove");
    focus(STATS);
    assert_label_shown(panel(ABILITIES), "Flying, Deathtouch", true);
    focus(ABILITIES);
    press("Deathtouch");
    tap(240, 300);
    press("Remove");
    assert(tracker_find_marker(&tracker.active, "Deathtouch", MARK_COUNTER) < 0);
    assert(tracker_find_marker(&tracker.active, "Deathtouch", MARK_ABILITY) < 0);
    assert(tracker_find_marker(&tracker.active, "Flying", MARK_ABILITY) >= 0);
    focus(STATS);
    tap_panel(STATS, 40, 35);
    assert_stats(-8, 11);
    screenshot("sections-creature-stats.ppm");
    reset_tracker();
}

static void test_treasure_and_side_button(void)
{
    tap_panel(QUANTITY, 38, 40);
    press_edit(QUANTITY);
    select_suggestion("Treasure");
    assert(tracker.active.mode == TRACK_NONCREATURE && !strcmp(tracker.active.name, "Treasure"));
    assert(lv_obj_get_child_count(play_screen) == 1);
    assert(lv_obj_get_height(panel(QUANTITY)) >= MTG_SCREEN_SIZE - MTG_SPACE_SM);
    assert(label_on(play_screen, "Treasure") && !button("Treasure") && !button("+"));
    assert(!label_on(play_screen, "Abilities") && !label_on(play_screen, "Power / Toughness"));
    assert(quantity_font(1));
    assert_drag_focus(panel_point(QUANTITY, 50, 88), 0, -145, 0, QUANTITY);
    assert_drag_focus(panel_point(QUANTITY, 50, 18), 0, 220, 0, QUANTITY);
    assert(lv_obj_get_child_count(play_screen) == 1);
    tap_panel(QUANTITY, 38, 40);
    assert(quantity_font(2));
    screenshot("sections-treasure.ppm");

    press_side(180);
    assert(button("Reset") && button("Cancel"));
    press_side(1150);
    assert(lv_screen_active() == settings_screen);
    press("Done");
    assert(lv_screen_active() == quick_screen);
    press("Cancel");
    assert(label_on(play_screen, "Treasure") && quantity_font(2));
    // Interrupt an active edit. Holding through Done must produce one event.
    key_level = 0;
    step(850);
    lv_point_t point = panel_point(QUANTITY, 38, 40);
    finger_down(point.x, point.y);
    step(350);
    assert(lv_screen_active() == settings_screen);
    step(800);
    finger_up();
    press("Done");
    step(1100);
    assert(lv_screen_active() == play_screen && !button("Reset") && quantity_font(2));
    key_level = 1;
    step(100);
    assert(!button("Reset"));
    reset_tracker();

    press_edit(QUANTITY);
    press("G");
    swipe(360, 30, 140, 30);
    assert(lv_screen_active() == play_screen && button("O"));
    press_side(1150);
    assert(lv_screen_active() == settings_screen);
    press("Done");
    assert(button("O") && !button("Reset"));
    press("Cancel");
    assert_fresh();
    press_edit(QUANTITY);
    select_suggestion("Goblin Warrior");
    assert(!strcmp(tracker.active.name, "Goblin Warrior"));
    reboot();
    assert_fresh();
}

static lv_obj_t *dice_heading(const char *name)
{
    lv_obj_t *heading = lv_obj_get_child(dice_screen, 1);
    assert(lv_obj_check_type(heading, &lv_label_class));
    const char *stacked = lv_label_get_text(heading);
    for (size_t i = 0; name[i]; ++i) {
        if (i && *stacked++ != '\n') return NULL;
        if (*stacked++ != name[i]) return NULL;
    }
    return *stacked ? NULL : heading;
}

static void assert_dice(const char *die)
{
    assert(lv_screen_active() == dice_screen);
    lv_obj_t *heading = dice_heading(die);
    assert(heading && lv_obj_is_visible(heading));
    assert(lv_obj_get_style_text_align(heading, 0) == LV_TEXT_ALIGN_CENTER);
    assert(abs(center(heading).y - MTG_SCREEN_SIZE / 2) <= 1);
    lv_point_t first, last;
    lv_label_get_letter_pos(heading, 0, &first);
    lv_label_get_letter_pos(heading, 2 * (strlen(die) - 1), &last);
    assert(last.y == first.y + (int)(strlen(die) - 1) * lv_obj_get_style_text_font(heading, 0)->line_height);
}

static void swipe_to_transfers(void)
{
    assert(lv_screen_active() == play_screen);
    tracker_record_t before = tracker.active;
    swipe(85, 240, 350, 240);
    assert(lv_screen_active() == transfer_screen && !imu.active);
    assert(!memcmp(&before, &tracker.active, sizeof(before)));
}

static void swipe_from_transfers(void)
{
    assert(lv_screen_active() == transfer_screen && !button("Back"));
    swipe(390, 240, 70, 240);
    assert(lv_screen_active() == play_screen);
}

static void swipe_to_dice(lv_point_t start, const char *die)
{
    swipe(start.x, start.y, LV_MAX(1, start.x - 200), start.y);
    assert_dice(die);
}

// Drag past one item's midpoint, then hold briefly before release to suppress momentum.
static void pick_one(int direction)
{
    int y = direction > 0 ? 395 : 85;
    finger_down(240, y);
    for (unsigned i = 0; i < 5; ++i) {
        y -= 60 * direction;
        finger_move(240, y);
    }
    step(160);
    finger_up();
    step(700);
}

// Match visible artwork against a settled page translated by its real origin.
// Off-screen or blank pages cannot pass by matching a shared background.
static void assert_sliding_artwork(lv_obj_t *page, const uint16_t *settled)
{
    lv_area_t area;
    lv_obj_get_coords(page, &area);
    uint16_t bg = lv_color_to_u16(mtg_palette().background);
    unsigned ink = 0, matched = 0;
    for (int y = 90; y < 420; ++y) {
        for (int x = LV_MAX(area.x1, 0); x <= LV_MIN(area.x2, MTG_SCREEN_SIZE - 1); ++x) {
            uint16_t expected = settled[y * MTG_SCREEN_SIZE + x - area.x1];
            if (expected == bg) continue;
            ++ink;
            matched += framebuffer[y * MTG_SCREEN_SIZE + x] == expected;
        }
    }
    assert(ink > 100 && matched * 100 >= ink * 98);
    // The physical bottom edge must show only these two page images, with
    // no extra horizontal scrollbar as the pages move.
    for (int y = MTG_SCREEN_SIZE - 4; y < MTG_SCREEN_SIZE; ++y)
        for (int x = LV_MAX(0, area.x1); x <= LV_MIN(area.x2, MTG_SCREEN_SIZE - 1); ++x)
            assert(framebuffer[y * MTG_SCREEN_SIZE + x] == settled[y * MTG_SCREEN_SIZE + x - area.x1]);
}

// Render each distinct solid backing at rest. Comparing these independent
// references keeps every glyph, divider and antialiased button edge under test.
enum { TRACKER_FADE_END = MTG_SCREEN_SIZE / 4 };

typedef struct {
    uint16_t *pixels[TRACKER_FADE_END + 1];
} fade_reference_t;

static lv_color_t expected_tracker_fill(int x)
{
    mtg_palette_t p = mtg_palette();
    if (x <= 0) return p.focused;
    if (x >= TRACKER_FADE_END) return p.background;
    return lv_color_mix(p.background, p.focused, 255 * x / TRACKER_FADE_END);
}

static void capture_tracker_fade(fade_reference_t *fade)
{
    lv_obj_t *expanded = panel(QUANTITY);
    mtg_palette_t p = mtg_palette();
    uint16_t previous = 0;
    for (int x = 0; x <= TRACKER_FADE_END; ++x) {
        lv_color_t color = expected_tracker_fill(x);
        uint16_t pixel = lv_color_to_u16(color);
        if (x && pixel == previous) {
            fade->pixels[x] = fade->pixels[x - 1];
            continue;
        }
        previous = pixel;
        lv_obj_set_style_bg_color(expanded, color, 0);
        lv_refr_now(display);
        assert(framebuffer[0] == pixel);
        fade->pixels[x] = malloc(sizeof(framebuffer));
        assert(fade->pixels[x]);
        memcpy(fade->pixels[x], framebuffer, sizeof(framebuffer));
    }
    assert(fade->pixels[0][0] == lv_color_to_u16(p.focused));
    assert(fade->pixels[TRACKER_FADE_END][0] == lv_color_to_u16(p.background));
    lv_obj_remove_local_style_prop(expanded, LV_STYLE_BG_COLOR, 0);
    lv_refr_now(display);
    assert(!memcmp(framebuffer, fade->pixels[0], sizeof(framebuffer)));
}

static void free_tracker_fade(fade_reference_t *fade)
{
    for (int x = TRACKER_FADE_END; x >= 0; --x)
        if (!x || fade->pixels[x] != fade->pixels[x - 1]) free(fade->pixels[x]);
}

typedef struct {
    lv_obj_t *left, *right;
    const uint16_t *left_pixels, *right_pixels;
    const fade_reference_t *fade;
    unsigned frames;
} pager_reference_t;

static void assert_pager_frame(const pager_reference_t *reference)
{
    int left_x = lv_obj_get_x(reference->left), right_x = lv_obj_get_x(reference->right);
    if (reference->fade) {
        // Check the exact interpolation even when adjacent steps quantize
        // to the same panel color. An inactive Tracker is reset at landing.
        lv_obj_t *expanded = lv_obj_get_child(play_screen, QUANTITY);
        assert(lv_color_eq(lv_obj_get_style_bg_color(expanded, 0), expected_tracker_fill(right_x)));
    }
    if (left_x == 0 && right_x == 0) {
        const uint16_t *page = lv_screen_active() == reference->left ? reference->left_pixels : reference->right_pixels;
        assert(!memcmp(framebuffer, page, sizeof(framebuffer)));
        return;
    }
    assert(left_x <= 0 && right_x >= 0 && left_x + MTG_SCREEN_SIZE == right_x);
    const uint16_t *right = reference->right_pixels;
    if (reference->fade) right = reference->fade->pixels[LV_MIN(right_x, TRACKER_FADE_END)];
    for (int row = 0; row < MTG_SCREEN_SIZE; ++row) {
        int start = row * MTG_SCREEN_SIZE;
        assert(!memcmp(framebuffer + start, reference->left_pixels + start - left_x,
                       right_x * sizeof(*framebuffer)));
        assert(!memcmp(framebuffer + start + right_x, right + start,
                       (MTG_SCREEN_SIZE - right_x) * sizeof(*framebuffer)));
    }
}

static void compare_pager_frame(lv_event_t *event)
{
    pager_reference_t *reference = lv_event_get_user_data(event);
    assert_pager_frame(reference);
    ++reference->frames;
}

static void check_partial_pager_frames(pager_reference_t reference, unsigned rows, unsigned swipes)
{
    static uint16_t strip[MTG_SCREEN_SIZE * 128];
    assert(rows <= 128);
    lv_display_set_buffers(display, strip, NULL, rows * MTG_SCREEN_SIZE * sizeof(*strip), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_add_event_cb(display, compare_pager_frame, LV_EVENT_RENDER_READY, &reference);
    for (unsigned swipe_number = 0; swipe_number < swipes; ++swipe_number) {
        bool from_left = lv_screen_active() == reference.left;
        int direction = from_left ? -1 : 1;
        int start = from_left ? 415 : 65;
        int distance = 0;
        finger_down(start, 254);
        for (unsigned move = 0; move < 9; ++move) {
            distance += 21 + (swipe_number + move) % 13;
            finger = (lv_point_t){start + direction * distance, 254};
            step(40);
        }
        bool reverse = swipe_number % 4 == 0;
        if (reverse) {
            for (unsigned move = 0; move < 5; ++move) {
                distance -= 42;
                finger = (lv_point_t){start + direction * distance, 254};
                step(40);
            }
        }
        step(180);
        finger_up();
        step(220);
        assert(lv_obj_get_x(reference.left) == 0 && lv_obj_get_x(reference.right) == 0);
        bool landed_on_left = reverse ? from_left : !from_left;
        assert(lv_screen_active() == (landed_on_left ? reference.left : reference.right));
    }
    assert(reference.frames > 10 * swipes);
    printf("pager: %u complete dragged and settling frames matched both translated pages pixel-for-pixel\n",
           reference.frames);
    lv_display_remove_event_cb_with_user_data(display, compare_pager_frame, &reference);
    lv_display_set_buffers(display, compare_swapped ? wire_frame : framebuffer, NULL, sizeof(framebuffer),
                           LV_DISPLAY_RENDER_MODE_FULL);
}

static lv_draw_buf_malloc_cb_t original_draw_alloc;
static unsigned failed_page_previews;

static void *deny_page_preview(size_t bytes, lv_color_format_t format)
{
    if (bytes >= MTG_SCREEN_SIZE * MTG_SCREEN_SIZE * sizeof(uint16_t)) {
        ++failed_page_previews;
        return NULL;
    }
    return original_draw_alloc(bytes, format);
}

static void count_page_draw(lv_event_t *event)
{
    unsigned *count = lv_event_get_user_data(event);
    ++*count;
}

static void test_page_preview_cache(void)
{
    lv_draw_buf_handlers_t *handlers = lv_draw_buf_get_handlers();
    original_draw_alloc = handlers->buf_malloc_cb;
    lv_obj_t *bottom = lv_display_get_layer_bottom(display);
    unsigned draws = 0, source_draws = 0;
    lv_obj_add_event_cb(play_screen, count_page_draw, LV_EVENT_DRAW_MAIN, &source_draws);
    lv_obj_add_event_cb(dice_screen, count_page_draw, LV_EVENT_DRAW_MAIN, &draws);
    // Exercise both images, neither image and just the retained incoming
    // image. Return directly to the original tracker after each drag.
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        handlers->buf_malloc_cb = attempt == 0 || attempt == 3 ? deny_page_preview : original_draw_alloc;
        // Partial rendering probes INVALIDATE_AREA when sizing every strip.
        // Those probes must not discard the outgoing image on the device.
        static uint16_t strip[MTG_SCREEN_SIZE * 36];
        if (attempt == 2)
            lv_display_set_buffers(display, strip, NULL, sizeof(strip), LV_DISPLAY_RENDER_MODE_PARTIAL);
        draws = 0;
        finger_down(390, 240);
        source_draws = 0;
        finger_move(315, 240);
        assert(lv_obj_get_x(play_screen) < 0 && lv_obj_is_hidden(bottom));
        finger_move(290, 240);
        finger_move(265, 240);
        if (attempt == 0) assert(failed_page_previews >= 2 && draws > 1 && source_draws > 1);
        else if (attempt == 3) assert(draws == 1 && source_draws > 1);
        else assert(draws == 1 && source_draws == 1);

        if (attempt == 1) {
            // Changing active artwork while the finger is stationary must
            // immediately repaint it, without discarding the unchanged Dice.
            lv_obj_t *patch = lv_obj_create(play_screen);
            lv_obj_remove_style_all(patch);
            lv_obj_set_pos(patch, 250, 100);
            lv_obj_set_size(patch, 16, 16);
            lv_obj_set_style_bg_color(patch, lv_color_hex(0xff00ff), 0);
            lv_obj_set_style_bg_opa(patch, LV_OPA_COVER, 0);
            step(80);
            int x = 258 + lv_obj_get_x(play_screen);
            assert(framebuffer[108 * MTG_SCREEN_SIZE + x] == lv_color_to_u16(lv_color_hex(0xff00ff)));
            assert(source_draws > 1 && draws == 1);
            lv_obj_delete(patch);
        }

        if (attempt == 2) {
            lv_obj_t *picker = lv_obj_get_child(dice_screen, 0);
            lv_obj_scroll_to_y(picker, MTG_SCREEN_SIZE, LV_ANIM_ON);
            assert(lv_obj_is_scrolling(picker));
            finger_move(240, 240);
            finger_move(215, 240);
            assert(draws > 1);
            lv_obj_scroll_to_y(picker, 0, LV_ANIM_OFF);
        }
        play_gesture_cancel();
        page_slide_finish();
        finger_up();
        assert(!lv_obj_is_hidden(bottom) && lv_screen_active() == play_screen);
        assert(lv_obj_get_style_opa_layered(play_screen, 0) == LV_OPA_COVER);
    }
    handlers->buf_malloc_cb = original_draw_alloc;
    lv_display_set_buffers(display, compare_swapped ? wire_frame : framebuffer, NULL, sizeof(framebuffer),
                           LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_t *disp = lv_obj_get_display(play_screen);
    lv_obj_t *underlay = lv_obj_create(lv_display_get_layer_bottom(disp));
    finger_down(390, 240);
    finger_move(300, 240);
    assert(!lv_obj_is_hidden(bottom));
    play_gesture_cancel();
    finger_up();
    lv_obj_delete(underlay);
    lv_obj_set_hidden(bottom, true);
    finger_down(390, 240);
    finger_move(300, 240);
    play_gesture_cancel();
    finger_up();
    assert(lv_obj_is_hidden(bottom));
    lv_obj_set_hidden(bottom, false);
    lv_obj_remove_event_cb_with_user_data(dice_screen, count_page_draw, &draws);
    lv_obj_remove_event_cb_with_user_data(play_screen, count_page_draw, &source_draws);
    reboot();
}

static void test_horizontal_pager(void)
{
    static uint16_t tracker_view[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    static uint16_t dice_view[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    reboot();
    lv_refr_now(display);
    memcpy(tracker_view, framebuffer, sizeof(tracker_view));
    swipe_to_dice((lv_point_t){340, 240}, "Coin");
    lv_refr_now(display);
    memcpy(dice_view, framebuffer, sizeof(dice_view));
    swipe(140, 240, 350, 240);
    assert_fresh();

    assert(!device_group()->saved.id);
    swipe(85, 240, 350, 240);
    assert(lv_screen_active() == play_screen);
    assert(device_group_create());
    step(100);

    // Both directions of a plain slide use cropped strip updates. Switching
    // neighbors mid-drag must restore continuous frames for the textured tray.
    unsigned full_frames = frame_requests;
    swipe_to_transfers();
    static uint16_t transfers_view[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    memcpy(transfers_view, framebuffer, sizeof(transfers_view));
    finger_down(205, 240);
    finger_move(305, 240); // Beyond the leftmost page.
    assert(lv_obj_get_x(transfer_screen) == 0);
    // Reversing moves the pages immediately, without consuming the 100 px
    // already spent pushing against the hard stop.
    finger_move(250, 240);
    assert(abs(lv_obj_get_x(transfer_screen) + 55) < 5);
    step(200);
    finger_up();
    step(200);
    assert(lv_screen_active() == transfer_screen);
    swipe(350, 240, 95, 240);
    assert_fresh();

    assert(frame_requests == full_frames);
    fade_reference_t fade;
    capture_tracker_fade(&fade);
    pager_reference_t transfers = {transfer_screen, play_screen, transfers_view, tracker_view, &fade, 0};
    pager_reference_t dice = {play_screen, dice_screen, tracker_view, dice_view, NULL, 0};

    // Cross the quarter-width boundary in both directions, one pixel at a time.
    // Cross both boundaries twice between timer ticks, without letting a
    // previous preview settle or a stale fill survive in the Dice snapshot.
    finger_down(140, 240);
    const int offsets[] = {
        60, TRACKER_FADE_END - 1, TRACKER_FADE_END, TRACKER_FADE_END + 1, 320,
        TRACKER_FADE_END + 1, TRACKER_FADE_END, TRACKER_FADE_END - 1, 60, -100, 240, -100, 60
    };
    for (unsigned i = 0; i < sizeof(offsets) / sizeof(*offsets); ++i) {
        finger = (lv_point_t){140 + offsets[i], 240};
        lv_indev_read(touch);
        lv_refr_now(display);
        assert(lv_obj_get_x(play_screen) == offsets[i]);
        assert_pager_frame(offsets[i] > 0 ? &transfers : &dice);
    }
    play_gesture_cancel();
    finger_up();
    assert(lv_screen_active() == play_screen && lv_obj_get_x(play_screen) == 0);
    assert_pager_frame(&transfers);

    // Start on Transfers too. The highlight returns only in the last quarter
    // and disappears again if the finger backs out across that boundary.
    swipe_to_transfers();
    finger_down(430, 240);
    const int remaining[] = {
        320, TRACKER_FADE_END + 1, TRACKER_FADE_END, TRACKER_FADE_END - 1, 60,
        TRACKER_FADE_END, TRACKER_FADE_END + 1, 60
    };
    for (unsigned i = 0; i < sizeof(remaining) / sizeof(*remaining); ++i) {
        finger_move(430 - MTG_SCREEN_SIZE + remaining[i], 240);
        assert(lv_obj_get_x(play_screen) == remaining[i]);
        assert_pager_frame(&transfers);
    }
    step(180);
    finger_up();
    step(220);
    assert(lv_screen_active() == play_screen && lv_obj_get_x(play_screen) == 0);
    assert_pager_frame(&transfers);
    full_frames = frame_requests;

    // Reverse across the middle page without lifting. Neither inactive
    // neighbor may leave its snapshot or page offset behind on the other side.
    finger_down(230, 240);
    finger_move(430, 240);
    assert(lv_obj_get_x(play_screen) == 200 && lv_obj_get_x(transfer_screen) == -280);
    assert_pager_frame(&transfers);
    assert(frame_requests == full_frames);
    finger_move(40, 240);
    assert(frame_requests > full_frames);
    assert(lv_obj_get_x(play_screen) == -190 && lv_obj_get_x(dice_screen) == 290);
    assert(lv_obj_get_x(transfer_screen) == 0);
    assert_sliding_artwork(play_screen, tracker_view);
    assert_sliding_artwork(dice_screen, dice_view);
    finger_move(230, 240);
    finger_up();
    step(200);
    assert_fresh();

    finger_down(340, 240);
    finger_move(142, 242);
    lv_refr_now(display);
    int offset = lv_obj_get_x(play_screen);
    assert(abs(offset + 198) < 15 && lv_obj_get_x(dice_screen) == MTG_SCREEN_SIZE + offset);
    assert_sliding_artwork(play_screen, tracker_view);
    assert_sliding_artwork(dice_screen, dice_view);
    screenshot("tracker-dice-held.ppm");
    finger_move(285, 245); // Move back toward Tracker before release.
    assert(abs(lv_obj_get_x(play_screen) + 55) < 15);
    step(250);
    finger_up();
    step(200);
    assert(lv_obj_get_x(play_screen) == 0 && !imu.active);
    assert_fresh();

    // Recent motion decides a short flick. The same travel with a pause
    // above canceled. The orthogonal drift cannot scroll the die picker.
    finger_down(320, 240);
    finger = (lv_point_t){275, 248};
    step(30);
    finger = (lv_point_t){237, 255};
    step(30);
    finger_up();
    step(200);
    assert_dice("Coin");
    assert(imu.active && lv_obj_get_x(dice_screen) == 0);
    finger_down(210, 240);
    finger_move(108, 235); // Beyond Dice's outer edge.
    assert(lv_obj_get_x(dice_screen) == 0);
    finger_move(168, 235);
    assert(abs(lv_obj_get_x(dice_screen) - 60) < 5);
    step(200);
    finger_up();
    step(200);
    assert_dice("Coin");

    finger_down(130, 270);
    finger_move(260, 275); // Lock horizontal, then drift vertically.
    finger_move(345, 115);
    lv_refr_now(display);
    offset = lv_obj_get_x(dice_screen);
    assert(abs(offset - 215) < 15 && lv_obj_get_x(play_screen) == offset - MTG_SCREEN_SIZE);
    assert_sliding_artwork(dice_screen, dice_view);
    assert_sliding_artwork(play_screen, tracker_view);
    finger_up();
    step(200);
    assert_fresh();

    // Interrupt a held reveal with the side key. On dismissing the dialog,
    // the committed Tracker page must be back at its origin and interactive.
    finger_down(340, 240);
    finger_move(200, 240);
    assert(lv_obj_get_x(play_screen) < 0 && !imu.active);
    press_side(180);
    assert(lv_screen_active() == quick_screen);
    finger_up();
    press("Cancel");
    assert(lv_obj_get_x(play_screen) == 0);
    assert_fresh();
    swipe_to_dice((lv_point_t){340, 240}, "Coin");
    swipe(140, 240, 350, 240);
    assert_fresh();
    check_partial_pager_frames(dice, 128, 40);
    full_frames = frame_requests;
    check_partial_pager_frames(transfers, 36, 8);
    free_tracker_fade(&fade);
    assert(frame_requests == full_frames);
    assert(device_group_forget());
    step(100);
}

static void test_dice_navigation(void)
{
    assert_fresh();
    press_edit(QUANTITY);
    select_suggestion("Rabbit");

    // Once a hold edits the count, moving the same finger left cannot also navigate.
    lv_point_t start = panel_point(QUANTITY, 60, 30);
    finger_down(start.x, start.y);
    step(650);
    finger_move(start.x - 120, start.y);
    finger_up();
    assert(quantity_font(10));

    // Start on the actual expanded quantity value. Its tap and hold both edit
    // a nonzero count, so an accidental edit in either direction is observable.
    swipe_to_dice(center(label_on(panel(QUANTITY), "10")), "Coin");
    assert(tracker.active.quantity == 10);
    pick_one(1);
    assert_dice("d4");

    press_side(1150);
    assert(lv_screen_active() == settings_screen);
    press("Done");
    assert_dice("d4");
    press_side(180);
    assert(lv_screen_active() == quick_screen && button("Back"));
    press("Back");
    assert_dice("d4");
    assert(imu.active && tracker.active.quantity == 10);

    // A return swipe beginning on the selector must not advance it as a tap.
    start = (lv_point_t){240, 250};
    swipe(start.x, start.y, start.x + 195, start.y);
    assert(section_expanded(QUANTITY) && quantity_font(10));

    press_edit(ABILITIES);
    select_suggestion("Flying");
    press("Flying");
    tap(240, 140);
    press("Save");
    press_edit(ABILITIES);
    select_suggestion("Absorb");
    tap(240, 140);
    press("Add");
    focus(STATS);
    drag_panel(STATS, 20, 65, 35, 0);
    drag_panel(STATS, 45, 35, 65, 0);
    assert_stats(1, -1);
    tracker_record_t before = tracker.active;

    swipe_to_dice(panel_point(STATS, 60, 50), "d4");
    swipe(100, 240, 320, 240);
    assert(section_expanded(STATS) && !memcmp(&before, &tracker.active, sizeof(before)));
    assert_section_contents();
    assert_label_shown(panel(ABILITIES), "Flying, Absorb 2", true);

    press_side(1150);
    assert(lv_screen_active() == settings_screen);
    press("Done");
    assert(section_expanded(STATS) && !memcmp(&before, &tracker.active, sizeof(before)));
    assert_section_contents();
    assert_label_shown(panel(ABILITIES), "Flying, Absorb 2", true);

    // Give the list enough rows to scroll. Horizontal and vertical drags
    // starting on the same row should navigate and scroll, respectively.
    assert(tracker_add_marker(&tracker.active, "Shield", MARK_COUNTER));
    assert(tracker_add_marker(&tracker.active, "Stun", MARK_COUNTER));
    assert(tracker_add_marker(&tracker.active, "Haste", MARK_COUNTER));
    focus(ABILITIES);
    start = center(button("Absorb 2"));
    swipe_to_dice(start, "d4");
    swipe(100, 240, 320, 240);
    assert(section_expanded(ABILITIES) && button("Absorb 2"));
    lv_obj_t *list = lv_obj_get_parent(button("Absorb 2"));
    assert(lv_obj_get_scroll_y(list) == 0);
    unsigned requests = region_requests;
    swipe(start.x, start.y, start.x, start.y - 80);
    step(300);
    assert(section_expanded(ABILITIES) && lv_obj_get_scroll_y(list) > 0);
    assert_list_presented(list, requests);

    swipe_to_dice(center(section_edit(ABILITIES)), "d4");
    swipe(100, 240, 320, 240);
    reset_tracker();
    tap_panel(QUANTITY, 38, 40);
    assert(quantity_font(1));
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "d4");
    reboot();
    assert_fresh();
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "Coin");
    swipe(100, 240, 320, 240);
    assert_fresh();
}

static float up_height(dice_vec3_t point, dice_vec3_t up)
{
    return point.x * up.x + point.y * up.y + point.z * up.z;
}

// Read the transformed geometry as a player would, independently of the
// RNG's recorded result and the code that chose a landing orientation.
static unsigned upper_mark(const dice_shape_t *shape, const dice_pose_t *pose)
{
    dice_vec3_t up = dice_tray_up(shape);
    float highest = -100.0f;
    unsigned mark = 0;
    if (shape->marking == DICE_TIP_NUMBERS) {
        float top_y = 100.0f;
        unsigned screen_tip = 0;
        for (unsigned i = 0; i < shape->vertex_count; ++i) {
            dice_vec3_t vertex = dice_rotate(&pose->rotation, shape->vertices[i]);
            float h = up_height(vertex, up);
            if (h > highest) {
                highest = h;
                mark = i + 1; // The numeral attached to this tip on each adjoining face.
            }
            if (vertex.y < top_y) {
                top_y = vertex.y;
                screen_tip = i + 1;
            }
        }
        assert(screen_tip == mark);
    } else {
        for (unsigned i = 0; i < shape->face_count; ++i) {
            const dice_face_t *face = &shape->faces[i];
            float h = up_height(dice_rotate(&pose->rotation, face->normal), up);
            if (h > highest) {
                highest = h;
                mark = face->value;
            }
        }
    }
    return mark;
}

static void test_landing_orientations(void)
{
    const char *expected[] = {"Coin","d4","d6","d8","d10","d12","d20"};
    const unsigned sides[] = {2,4,6,8,10,12,20};
    const uint32_t motions[] = {0, 0x697ca618, UINT32_MAX};
    dice_catalog_init();
    assert(DICE_COUNT == sizeof(expected) / sizeof(*expected));
    for (unsigned item = 0; item < DICE_COUNT; ++item) {
        const dice_shape_t *shape = &dice_catalog[item];
        assert(!strcmp(shape->label,expected[item]) && shape->outcome_count == sides[item]);
        dice_roll_t roll;
        dice_roll_init(&roll, shape);
        for (unsigned outcome = 1; outcome <= shape->outcome_count; ++outcome) {
            for (unsigned i = 0; i < sizeof(motions) / sizeof(*motions); ++i) {
                supply_throw(shape->outcome_count, outcome, motions[i]);
                dice_roll_start(&roll, esp_random);
                dice_pose_t landed = dice_roll_pose(&roll, DICE_ROLL_DURATION_MS);
                unsigned visible = upper_mark(shape, &landed);
                if (visible != outcome)
                    fprintf(stderr, "%s landed %u; geometry reads %u\n",shape->label,outcome,visible);
                assert(next_word == 3 && roll.outcome == outcome && visible == outcome);
            }
        }
    }
}

static unsigned rgb565_distance(uint16_t a, uint16_t b)
{
    return abs((int)(a >> 11) - (int)(b >> 11)) * 2 +
           abs((int)((a >> 5) & 63) - (int)((b >> 5) & 63)) +
           abs((int)(a & 31) - (int)(b & 31)) * 2;
}

typedef struct { uint16_t color; unsigned tolerance; } result_ink_t;

static result_ink_t result_ink(void)
{
    mtg_palette_t p = mtg_palette();
    uint16_t text = lv_color_to_u16(p.text);
    unsigned separation = LV_MIN(rgb565_distance(text, lv_color_to_u16(p.muted)),
                                 rgb565_distance(text, lv_color_to_u16(p.accent)));
    return (result_ink_t){text, LV_MAX(2, separation / 2)};
}

static lv_area_t mark_bounds(const lv_area_t *window, result_ink_t ink)
{
    lv_area_t box = {window->x2 + 1, window->y2 + 1, window->x1 - 1, window->y1 - 1};
    for (int y = window->y1; y <= window->y2; ++y) {
        for (int x = window->x1; x <= window->x2; ++x) {
            if (rgb565_distance(framebuffer[y * MTG_SCREEN_SIZE + x], ink.color) > ink.tolerance) continue;
            box.x1 = LV_MIN(box.x1, x);
            box.y1 = LV_MIN(box.y1, y);
            box.x2 = LV_MAX(box.x2, x);
            box.y2 = y;
        }
    }
    return box;
}

static const lv_area_t piece_window = {130, 160, 349, 384};

// Read a normalized 5 × 7 silhouette against independently drawn numerals.
// Area coverage tolerates the small landing yaw and antialiased stroke edges.
static unsigned rendered_d6_number(void)
{
    static const char digits[6][7][6] = {
        {".XX..", "XXX..", "..X..", "..X..", "..X..", "..X..", "XXXXX"},
        {".XXX.", "X...X", "....X", "...X.", "..X..", ".X...", "XXXXX"},
        {".XXX.", "X...X", "....X", "..XX.", "....X", "....X", "XXXX."},
        {"...X.", "..XX.", "..XX.", ".X.X.", "XXXXX", "...X.", "...X."},
        {"XXXXX", "X....", "X....", "XXXX.", "....X", "....X", "XXXX."},
        {".XXX.", "XX...", "XXXX.", "X...X", "X...X", ".XXX.", ".XXX."} // underlined six
    };
    lv_refr_now(display);
    // This interior of the upright winning face excludes its rim even when
    // a monochrome preset uses the same ink for the numeral and the outline.
    const lv_area_t face_window = {195, 167, 284, 266};
    result_ink_t ink = result_ink();
    lv_area_t bounds = mark_bounds(&face_window, ink);
    int width = lv_area_get_width(&bounds), height = lv_area_get_height(&bounds);
    assert(width >= 5 && height >= 16);
    unsigned errors[6] = {0};
    for (int row = 0; row < 7; ++row) {
        for (int col = 0; col < 5; ++col) {
            int left = bounds.x1 + width * col / 5;
            int right = bounds.x1 + width * (col + 1) / 5;
            int top = bounds.y1 + height * row / 7;
            int bottom = bounds.y1 + height * (row + 1) / 7;
            int marks = 0;
            for (int y = top; y < bottom; ++y)
                for (int x = left; x < right; ++x)
                    marks += rgb565_distance(framebuffer[y * MTG_SCREEN_SIZE + x], ink.color) <= ink.tolerance;
            bool filled = 10 * marks >= 3 * (right - left) * (bottom - top);
            for (unsigned d = 0; d < 6; ++d) errors[d] += filled != (digits[d][row][col] == 'X');
        }
    }
    unsigned best = 0;
    for (unsigned d = 1; d < 6; ++d) if (errors[d] < errors[best]) best = d;
    assert(errors[best] * 3 < 5 * 7); // At least two thirds of the cells agree.
    for (unsigned d = 0; d < 6; ++d) assert(d == best || errors[d] > errors[best]);
    return best + 1;
}

static void tap_roll(unsigned sides, unsigned outcome)
{
    assert(host_entropy_active);
    supply_throw(sides, outcome, 0x8f3b5611u * outcome);
    finger_down(240, 240);
    touching = false;
    // Locate the input tick that releases the finger and starts the roll.
    for (unsigned i = 0; i < 10 && next_word < 3; ++i) step(10);
    assert(next_word == 3);
}


// Real pointer samples with no intervening timer poll: the endpoint arrives
// with the release and the next press can follow on the very next read.
static void sampled_swipe(lv_point_t start, int end_x, int end_y)
{
    finger = start;
    touching = true;
    lv_indev_read(touch);
    lv_tick_inc(35);
    finger = (lv_point_t){end_x, end_y};
    touching = false;
    lv_indev_read(touch);
    step(200);
}

static void test_interrupted_page_swipes(void)
{
    reboot();
    lv_point_t count = panel_point(QUANTITY, 70, 30);
    tap(count.x, count.y);
    assert(tracker.active.quantity == 1);

    // LVGL resets a device when a pointer owner is interrupted. That touch
    // can remain physically pressed, with no RELEASED delivered to the panel.
    finger_down(count.x, count.y);
    lv_indev_reset(touch, NULL);
    step(700);
    finger_up();
    assert(tracker.active.quantity == 1);

    // A control disabled before lift also gets no RELEASED. Immediately
    // swipe from a different widget, with the move coalesced into the lift.
    lv_obj_t *edit = section_edit(QUANTITY);
    lv_point_t pen = center(edit);
    finger_down(pen.x, pen.y);
    lv_obj_add_state(edit, LV_STATE_DISABLED);
    finger_up();
    lv_obj_remove_state(edit, LV_STATE_DISABLED);
    sampled_swipe(count, count.x - 215, count.y + 3);
    assert_dice("Coin");

    tap_roll(2, 1);
    // Cancel a live horizontal reveal while a toss is animating. The same
    // finger cannot finish the abandoned drag or trigger another roll.
    finger_down(100, 235);
    finger_move(205, 237);
    assert(lv_obj_get_x(dice_screen) > 0);
    lv_indev_reset(touch, NULL);
    step(60);
    assert(lv_obj_get_x(dice_screen) == 0);
    finger_up();
    sampled_swipe((lv_point_t){100, 240}, 330, 243);
    assert(lv_screen_active() == play_screen && tracker.active.quantity == 1);
    tap(count.x, count.y);
    assert(tracker.active.quantity == 2);
    reboot();
}

static void capture_sample_toss(void)
{
    bool sequence = getenv("MTG_DICE_CAPTURE_SEQUENCE") != NULL;
    const unsigned interval = 40;
    for (unsigned frame = 0; ; ++frame) {
        unsigned elapsed = frame * interval;
        if (sequence) {
            char filename[48];
            snprintf(filename, sizeof(filename), "dice-frame-%03u.ppm", frame);
            screenshot(filename);
        }
        if (elapsed == 320) screenshot("dice-tumble.ppm");
        if (elapsed == 920) screenshot("dice-bounce.ppm");
        if (elapsed >= DICE_ROLL_DURATION_MS) break;
        step(interval);
    }
}

static void test_d6_screen(void)
{
    assert_fresh();
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "Coin");
    pick_one(1);
    pick_one(1);
    assert_dice("d6");
    assert(dice_catalog[DICE_D6].marking == DICE_FACE_NUMBERS && rendered_d6_number() == 1);
    for (unsigned outcome = 1; outcome <= 6; ++outcome) {
        tap_roll(6, outcome);
        if (outcome == 4) capture_sample_toss();
        step(DICE_ROLL_DURATION_MS + 100);
        char name[32];
        snprintf(name, sizeof(name), "dice-landed-%u.ppm", outcome);
        screenshot(name);
        unsigned actual = rendered_d6_number();
        if (actual != outcome) fprintf(stderr, "Landed %u shows numeral %u\n", outcome, actual);
        assert(actual == outcome);
        // Both ends of the supported landing yaw must keep this glyph readable.
        const uint32_t motion[] = {0, UINT32_MAX};
        for (unsigned j = 0; j < 2; ++j) {
            supply_throw(6, outcome, motion[j]);
            tap(240, 240);
            step(DICE_ROLL_DURATION_MS + 100);
            assert(next_word == 3 && rendered_d6_number() == outcome);
        }
    }

    static uint16_t landed[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    memcpy(landed, framebuffer, sizeof(landed));
    swipe(240, 240, 110, 250);  // Left has no destination on Dice.
    swipe(240, 240, 435, 240);
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "d6");
    step(2000);
    lv_refr_now(display);
    assert(!memcmp(landed, framebuffer, sizeof(landed)));

    // Leave while airborne and return after the roll would have finished.
    tap_roll(6, 2);
    swipe(240, 240, 430, 255);
    assert_fresh();
    step(DICE_ROLL_DURATION_MS + 100);
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "d6");
    assert(rendered_d6_number() == 2);
    swipe(240, 240, 430, 240);
    assert_fresh();
}

static void move_board(float x, float y, float z, unsigned ms)
{
    imu.acceleration = (dice_vec3_t){x, y, z};
    step(ms);
}

static void shake_board(unsigned cycles)
{
    for (unsigned i = 0; i < cycles; ++i) {
        move_board(1.25f, 0, 1, 100);
        move_board(-1.25f, 0, 1, 100);
    }
}

static unsigned timer_count(void)
{
    unsigned count = 0;
    for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) ++count;
    return count;
}

static bool wall_strip_changed(const uint16_t *settled, lv_point_t dir, int start, int end)
{
    for (int distance = start; distance <= end; ++distance) {
        for (int cross = -140; cross <= 140; ++cross) {
            int x = 240 + dir.x * distance + dir.y * cross;
            int y = 240 + dir.y * distance + dir.x * cross;
            int pixel = y * MTG_SCREEN_SIZE + x;
            if (framebuffer[pixel] != settled[pixel]) return true;
        }
    }
    return false;
}

static void test_tilt_walls(void)
{
    static uint16_t settled[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    lv_refr_now(display);
    memcpy(settled, framebuffer, sizeof(settled));
    const lv_point_t directions[] = {{1, 0}, {-1, 0}, {0, -1}, {0, 1}};
    for (unsigned d = 0; d < 4; ++d) {
        lv_point_t dir = directions[d];
        bool reached_wall = false;
        imu.gyro = (dice_vec3_t){-dir.y * 0.8f, dir.x * 0.8f, 0};
        for (unsigned i = 1; i <= 40; ++i) {
            float angle = 0.016f * i;
            move_board(-dir.x * sinf(angle), -dir.y * sinf(angle), cosf(angle), 20);
            lv_refr_now(display);
            // A 320 px floor inside a 480 px display puts each impact 200 px
            // from center. Allow a pixel for antialiasing on the rotating outline.
            if (wall_strip_changed(settled, dir, 198, 200)) reached_wall = true;
            assert(!wall_strip_changed(settled, dir, 202, 208));
        }
        assert(reached_wall);
        imu.gyro = (dice_vec3_t){0};
        step(2000);
        lv_refr_now(display);
        assert(!memcmp(settled, framebuffer, sizeof(settled)));
        imu.gyro = (dice_vec3_t){dir.y * 0.8f, -dir.x * 0.8f, 0};
        for (int i = 39; i >= 0; --i) {
            float angle = 0.016f * i;
            move_board(-dir.x * sinf(angle), -dir.y * sinf(angle), cosf(angle), 20);
        }
        imu.gyro = (dice_vec3_t){0};
        move_board(0, 0, 1, 1600);
    }
}

static void test_flat_coin_rotation(void)
{
    // This board's stationary IMU readings on a flat table include slight X/Y bias.
    const dice_vec3_t flat = {0.020f, 0.069f, 0.993f};
    const dice_vec3_t still = {0.018f, 0.012f, -0.006f};
    imu.acceleration = flat;
    imu.gyro = still;
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "Coin");
    step(700);
    lv_refr_now(display);
    lv_area_t start = mark_bounds(&piece_window, result_ink());
    assert(lv_area_get_height(&start) >= 16);
    const int tolerance_px = 2;
    for (int direction = -1; direction <= 1; direction += 2) {
        // Four degrees of rotation in the plane, with a small start/stop impulse.
        imu.gyro.z = still.z + direction * 0.44f;
        move_board(flat.x + direction * 0.05f, flat.y, flat.z, 20);
        move_board(flat.x, flat.y, flat.z, 140);
        imu.gyro = still;
        move_board(flat.x - direction * 0.05f, flat.y, flat.z, 20);
        for (int elapsed = 0; elapsed < 1200; elapsed += 100) {
            move_board(flat.x, flat.y, flat.z, 100);
            lv_refr_now(display);
            lv_area_t mark = mark_bounds(&piece_window, result_ink());
            assert(lv_area_get_height(&mark) >= 16);
            assert(abs(mark.x1 + mark.x2 - start.x1 - start.x2) <= 2 * tolerance_px);
            assert(abs(mark.y1 + mark.y2 - start.y1 - start.y2) <= 2 * tolerance_px);
        }
    }
    imu.gyro = (dice_vec3_t){0};
    imu.acceleration = (dice_vec3_t){0, 0, 1};
}

static void test_shake_screen(void)
{
    reboot();
    test_flat_coin_rotation();
    pick_one(1);
    assert(imu.active);
    pick_one(1);
    assert_dice("d6");
    assert(imu.active && imu.starts == imu.stops + 1);
    move_board(0, 0, 1, 800);

    supply_throw(6, 5, 0x19417712);
    shake_board(13);
    move_board(0, 0, 1, 1800);
    assert(next_word == 3 && rendered_d6_number() == 5);
    move_board(0.25f, 0.1f, 3.1f, 40); // Set the landed five on the table.
    move_board(0, 0, 1, 900);
    assert(rendered_d6_number() == 5);

    test_tilt_walls();

    // A second deliberate shake can now start. Hide Dice during its toss.
    supply_throw(6, 4, 0x62171355);
    shake_board(3);
    assert(next_word == 3);
    press_side(1150);
    assert(lv_screen_active() == settings_screen && !imu.active);
    unsigned offscreen_polls = imu.polls;
    shake_board(4);
    assert(imu.polls == offscreen_polls);
    press("Done");
    assert_dice("d6");
    assert(imu.active);
    shake_board(4); // Movement already in progress at reentry is ignored.
    move_board(0, 0, 1, 1500);
    assert(rendered_d6_number() == 4);

    // Even moving the real tracker during a finger swipe cannot roll a die.
    finger_down(220, 240);
    shake_board(2);
    finger_move(420, 240);
    finger_up();
    step(180);
    assert_fresh();
    assert(!imu.active && imu.starts == imu.stops);
    imu.acceleration = (dice_vec3_t){0, 0, 1};

    unsigned first_rate = 0;
    unsigned tracker_timers = timer_count();
    for (unsigned visit = 0; visit < 3; ++visit) {
        unsigned starts = imu.starts;
        swipe_to_dice(panel_point(QUANTITY, 60, 30), "d6");
        assert(imu.active && imu.starts == starts + 1);
        assert(timer_count() == tracker_timers + 1);
        unsigned before = imu.polls;
        step(600);
        unsigned polls = imu.polls - before;
        if (!visit) first_rate = polls;
        assert(polls > 0 && abs((int)polls - (int)first_rate) <= 2);
        assert(rendered_d6_number() == 4);
        swipe(240, 240, 430, 240);
        assert(!imu.active && imu.starts == imu.stops);
        assert(timer_count() == tracker_timers);
        before = imu.polls;
        step(400);
        assert(imu.polls == before);
    }

    // Initialization failure produces no samples. Touch, page navigation
    // and RNG still go through the ordinary Dice screen.
    imu.available = false;
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "d6");
    step(700);
    tap_roll(6, 1);
    step(DICE_ROLL_DURATION_MS + 200);
    assert(rendered_d6_number() == 1);
    swipe(240, 240, 430, 240);
    assert_fresh();
    assert(!imu.active && imu.starts == imu.stops);
}

static void copy_landed_art(uint16_t art[200][200])
{
    lv_refr_now(display);
    for (int y = 0; y < 200; ++y)
        memcpy(art[y], &framebuffer[(140 + y) * MTG_SCREEN_SIZE + 140], sizeof(art[y]));
}

static void assert_roll_failure(const char *die, unsigned expected_reads, const uint16_t art[200][200])
{
    lv_refr_now(display);
    assert_dice(die);
    assert_label_shown(dice_screen, "Couldn't roll", true);
    assert_label_shown(dice_screen, "Retry", true);
    lv_obj_t *retry = button("Retry");
    assert(retry && lv_obj_get_width(retry) >= MTG_MIN_TOUCH && lv_obj_get_height(retry) >= MTG_MIN_TOUCH);
    assert_inside_display(retry);
    lv_obj_t *message = label_on(dice_screen, "Couldn't roll");
    assert_inside_display(message);
    lv_point_t text;
    lv_text_get_size(&text, lv_label_get_text(message), lv_obj_get_style_text_font(message, 0),
                     lv_obj_get_style_text_letter_space(message, 0), 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
    assert(text.x <= lv_obj_get_content_width(message));
    assert(stuck_reads == expected_reads);
    for (int y = 0; y < 200; ++y)
        assert(!memcmp(art[y], &framebuffer[(140 + y) * MTG_SCREEN_SIZE + 140], sizeof(art[y])));
}

static void test_dice_roll_failure(void)
{
    reboot();
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "Coin");
    pick_one(1);
    pick_one(1);
    tap_roll(6, 5);
    step(DICE_ROLL_DURATION_MS + 100);
    assert(rendered_d6_number() == 5);
    static uint16_t art[200][200];
    copy_landed_art(art);

    rng_stuck = true;
    stuck_reads = 0;
    tap(240, 240);
    assert_roll_failure("d6", 1 * DICE_RANDOM_ATTEMPTS, art);
    screenshot("dice-roll-retry.ppm");
    tap(240, 240); // Only the Retry control requests another draw.
    step(400);
    assert_roll_failure("d6", 1 * DICE_RANDOM_ATTEMPTS, art);
    for (unsigned i = 2; i <= 4; ++i) {
        press("Retry");
        assert_roll_failure("d6", i * DICE_RANDOM_ATTEMPTS, art);
    }

    rng_stuck = false;
    supply_throw(6, 3, 0x8f3b5611u * 3u);
    press("Retry");
    assert(next_word == 3);
    assert_label_shown(dice_screen, "Couldn't roll", false);
    assert_label_shown(dice_screen, "Retry", false);
    // A second contact while the recovered toss is airborne cannot reroll it.
    tap(240, 240);
    step(DICE_ROLL_DURATION_MS + 100);
    assert(rendered_d6_number() == 3);
    copy_landed_art(art);

    rng_stuck = true;
    move_board(0, 0, 1, 800);
    shake_board(3);
    assert_roll_failure("d6", 5 * DICE_RANDOM_ATTEMPTS, art);
    shake_board(8);
    move_board(0, 0, 1, 1800);
    assert_roll_failure("d6", 5 * DICE_RANDOM_ATTEMPTS, art);

    // Leaving a failed die, including by dragging horizontally from Retry,
    // must not schedule another draw or carry the error onto another page.
    pick_one(-1);
    assert_dice("d4");
    assert_label_shown(dice_screen, "Retry", false);
    pick_one(1);
    assert_dice("d6");
    assert_label_shown(dice_screen, "Retry", false);
    assert(rendered_d6_number() == 3);
    tap(240, 240);
    assert_roll_failure("d6", 6 * DICE_RANDOM_ATTEMPTS, art);
    lv_point_t start = center(button("Retry"));
    swipe(start.x, start.y, LV_MIN(start.x + 180, MTG_SCREEN_SIZE - 2), start.y);
    assert_fresh();
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "d6");
    assert_label_shown(dice_screen, "Retry", false);
    assert(stuck_reads == 6 * DICE_RANDOM_ATTEMPTS);

    tap(240, 240);
    assert_roll_failure("d6", 7 * DICE_RANDOM_ATTEMPTS, art);
    lv_color_t original_button = lv_obj_get_style_bg_color(button("Retry"), 0);
    mtg_theme_id_t original_theme = mtg_theme_current();
    // Interrupt an uncompleted Retry press with the hardware key.
    start = center(button("Retry"));
    finger_down(start.x, start.y);
    press_side(1150);
    assert(lv_screen_active() == settings_screen);
    finger_up();
    assert(device_settings_save_theme(mtg_theme_family_at(MTG_FAMILY_GUILDS, 6)));
    press("Done");
    assert_dice("d6");
    assert_label_shown(dice_screen, "Retry", false);
    assert(stuck_reads == 7 * DICE_RANDOM_ATTEMPTS);
    copy_landed_art(art);
    tap(240, 240);
    assert_roll_failure("d6", 8 * DICE_RANDOM_ATTEMPTS, art);
    assert(!lv_color_eq(original_button, lv_obj_get_style_bg_color(button("Retry"), 0)));

    assert(device_settings_save_theme(original_theme));
    pick_one(1);
    pick_one(1);
    assert_dice("d10");
    copy_landed_art(art);
    tap(240, 240);
    assert_roll_failure("d10", 9 * DICE_RANDOM_ATTEMPTS, art);
    rng_stuck = false;
    supply_throw(10, 9, 0x8f3b5611u * 9u);
    press("Retry");
    step(DICE_ROLL_DURATION_MS + 100);
    assert(next_word == 3);
    assert_label_shown(dice_screen, "Retry", false);
    copy_landed_art(art);
    // The shared control must roll the newly selected D10. The same normal
    // tap outcome and variation must reproduce its complete landed image.
    tap_roll(10, 9);
    step(DICE_ROLL_DURATION_MS + 100);
    lv_refr_now(display);
    for (int y = 0; y < 200; ++y)
        assert(!memcmp(art[y], &framebuffer[(140 + y) * MTG_SCREEN_SIZE + 140], sizeof(art[y])));
    // A coin normally accepts zero for its first face. A source stuck on that value
    // must still report a failure after checking its independent words.
    for (unsigned i = DICE_D10; i > DICE_COIN; --i) pick_one(-1);
    assert_dice("Coin");
    tap_roll(2, 2);
    step(DICE_ROLL_DURATION_MS + 100);
    copy_landed_art(art);
    rng_stuck = true;
    stuck_reads = 0;
    tap(240, 240);
    assert_roll_failure("Coin", 4, art);
    rng_stuck = false;
    supply_throw(2, 1, 0x8f3b5611u);
    press("Retry");
    step(DICE_ROLL_DURATION_MS + 100);
    lv_refr_now(display);
    assert(next_word == 3);
    assert_label_shown(dice_screen, "Retry", false);
    bool changed_face = false;
    for (int y = 0; y < 200; ++y)
        if (memcmp(art[y], &framebuffer[(140 + y) * MTG_SCREEN_SIZE + 140], sizeof(art[y])))
            changed_face = true;
    assert(changed_face);
    swipe(240, 240, 430, 240);
    assert_fresh();
}

static unsigned picker_index(void)
{
    assert(lv_screen_active() == dice_screen);
    for (unsigned i = 0; i < DICE_COUNT; ++i)
        if (dice_heading(dice_catalog[i].label)) return i;
    assert(!"Missing die name");
    return DICE_COUNT;
}

static void release_flick(int direction)
{
    int y = direction > 0 ? 380 : 130;
    finger_down(240, y);
    for (unsigned i = 0; i < 3; ++i) {
        y -= 65 * direction;
        finger = (lv_point_t){240, y};
        step(30);
    }
    finger_up();
}

static void flick_picker(int direction)
{
    release_flick(direction);
    step(1000);
}

static unsigned object_ink(const uint16_t floor_rows[MTG_SCREEN_SIZE][4])
{
    lv_refr_now(display);
    unsigned count = 0;
    for (unsigned y = 90; y < MTG_SCREEN_SIZE - 90; ++y)
        for (unsigned x = 90; x < MTG_SCREEN_SIZE - 90; ++x)
            if (framebuffer[y * MTG_SCREEN_SIZE + x] != floor_rows[y][x % 4]) ++count;
    return count;
}

static bool tray_edge_near(int x, int y)
{
    mtg_palette_t p = mtg_palette();
    uint16_t edge = lv_color_to_u16(lv_color_mix(p.title, p.background, LV_OPA_70));
    for (int j = LV_MAX(0, y - 1); j <= LV_MIN(MTG_SCREEN_SIZE - 1, y + 1); ++j)
        for (int i = LV_MAX(0, x - 1); i <= LV_MIN(MTG_SCREEN_SIZE - 1, x + 1); ++i)
            if (framebuffer[j * MTG_SCREEN_SIZE + i] == edge) return true;
    return false;
}

static unsigned tray_light(int x, int y)
{
    unsigned light = 0;
    for (int j = y; j < y + 4; ++j) {
        for (int i = x; i < x + 4; ++i) {
            lv_color16_t rgb;
            memcpy(&rgb, &framebuffer[j * MTG_SCREEN_SIZE + i], sizeof(rgb));
            light += lv_color16_luminance(rgb);
        }
    }
    return light;
}

static void assert_wall_shades(void)
{
    lv_refr_now(display);
    // At panel precision the shaded floor should blend neighboring levels
    // within a row. A plain 565 gradient produces broad, solid stripes here.
    unsigned mixed_rows = 0;
    for (int y = 100; y < 360; ++y) {
        const uint16_t *row = &framebuffer[y * MTG_SCREEN_SIZE + 96];
        mixed_rows += row[0] != row[1] || row[0] != row[2] || row[0] != row[3];
    }
    assert(mixed_rows > 130);
    for (int i = 110; i < 370; i += 11) {
        // Top and left walls are shaded. Light picks out the opposite walls
        // and reaches further onto the floor away from the top wall.
        assert(tray_light(i, 72) < tray_light(i, 8));
        assert(tray_light(i, 65) < tray_light(25, i));
        assert(tray_light(25, i) < tray_light(465, i));
        assert(tray_light(465, i) < tray_light(i, 470));
        assert(tray_light(i, 100) < tray_light(i, 355));
        assert(tray_light(i, 410) < tray_light(i, 470));
    }
}

static void assert_picker_divider(bool visible)
{
    lv_obj_t *list = lv_obj_get_child(dice_screen, 0);
    int height = lv_obj_get_height(list);
    int offset = lv_obj_get_scroll_y(list) % height;
    lv_refr_now(display);
    assert((offset != 0) == visible);
    for (int x = 80; x <= 390; x += 13) {
        if (visible) assert(tray_edge_near(x, height - offset + 1));
        else assert(!tray_edge_near(x, 0) && !tray_edge_near(x, height - 1));
    }
}

static void assert_resting_box(void)
{
    lv_refr_now(display);
    const int last = MTG_SCREEN_SIZE - 1;
    // Find the left wall halfway down the screen. Its mirror about each axis
    // must form a centered square, with four lines continuing to the corners.
    int inset = 1;
    while (inset < MTG_SCREEN_SIZE / 3 && !tray_edge_near(inset, MTG_SCREEN_SIZE / 2)) ++inset;
    assert(inset > MTG_SCREEN_SIZE / 12 && inset < MTG_SCREEN_SIZE / 3);
    // Compare both clearances to the live tray outline and display edge.
    lv_area_t title;
    lv_obj_get_coords(dice_heading(dice_catalog[picker_index()].label), &title);
    int gap_to_tray = title.x1 - (last - inset);
    int gap_to_edge = last - title.x2;
    assert(gap_to_tray >= 0 && gap_to_edge >= 0 && abs(gap_to_tray - gap_to_edge) <= 2);
    for (int i = inset + 4; i < last - inset; i += 7) {
        assert(tray_edge_near(inset, i) && tray_edge_near(last - inset, i));
        assert(tray_edge_near(i, inset) && tray_edge_near(i, last - inset));
    }
    for (int i = 0; i <= inset; i += 3) {
        assert(tray_edge_near(i, i) && tray_edge_near(last - i, i));
        assert(tray_edge_near(i, last - i) && tray_edge_near(last - i, last - i));
    }
    // Between the heading, floor and bottom wall nothing else should peek
    // in from the previous or next tray when the picker is settled.
    for (int x = 130; x < 350; ++x) {
        for (int y = inset + 4; y < 120; ++y)
            assert(framebuffer[y * MTG_SCREEN_SIZE + x] == framebuffer[y * MTG_SCREEN_SIZE + 120 + x % 4]);
        for (int y = last - inset + 5; y <= last; ++y)
            assert(framebuffer[y * MTG_SCREEN_SIZE + x] == framebuffer[y * MTG_SCREEN_SIZE + 120 + x % 4]);
    }
    // Locate the outline in its actual palette ink. Any detached shadow
    // below it must still differ from the expected floor pixel for that row.
    uint16_t outline = lv_color_to_u16(mtg_palette().accent);
    for (int x = 190; x <= 290; x += 2) {
        int bottom = 120;
        // A nearly vertical antialiased edge can have low coverage for many
        // rows in one column. Include its solid edge in adjacent columns.
        for (int xx = x - 2; xx <= x + 2; ++xx) {
            int y = last - inset - 4;
            while (y > bottom && framebuffer[y * MTG_SCREEN_SIZE + xx] != outline) --y;
            bottom = LV_MAX(bottom, y);
        }
        assert(bottom > 120);
        for (int y = bottom + 4; y < last - inset - 4; ++y) {
            if (framebuffer[y * MTG_SCREEN_SIZE + x] != framebuffer[y * MTG_SCREEN_SIZE + 120 + x % 4]) {
                fprintf(stderr, "Unexpected pixel below %s at (%d,%d)\n", dice_catalog[picker_index()].label, x, y);
                screenshot("dice-unexpected-floor.ppm");
                assert(false);
            }
        }
    }
}

static void test_dice_picker(void)
{
    reboot();
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "Coin");
    assert_wall_shades();
    pick_one(1);
    pick_one(1);
    assert_dice("d6");
    // A short side-key press leaves an in-progress picker drag and the IMU active.
    key_level = 0;
    step(100);
    finger_down(220, 425);
    finger_move(225, 330);
    lv_obj_t *picker = lv_obj_get_child(dice_screen, 0);
    int32_t before = lv_obj_get_scroll_y(picker);
    key_level = 1;
    step(100);
    assert(lv_screen_active() == dice_screen && imu.active);
    finger_move(225, 155);
    assert(lv_obj_get_scroll_y(picker) > before);
    assert(dice_heading("d8"));
    finger_up();
    step(1000);
    reboot();
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "Coin");
    assert_resting_box();
    lv_obj_t *heading = dice_heading("Coin");
    lv_point_t anchor = center(heading);
    assert_picker_divider(false);
    finger_down(240, 405);
    finger_move(240, 285);
    assert_picker_divider(true);
    assert_dice("Coin");
    finger_move(240, 120);
    assert_dice("d4"); // The next die has crossed center while still dragging.
    assert(dice_heading("d4") == heading);
    lv_point_t moved = center(heading);
    assert(abs(moved.x - anchor.x) <= 1 && abs(moved.y - anchor.y) <= 1);
    assert_picker_divider(true);
    screenshot("dice-picker-drag.ppm");
    step(160);
    finger_up();
    step(700);
    assert_dice("d4");
    assert_picker_divider(false);
    assert_resting_box();

    // Horizontal drift after a vertical drag cannot also switch pages.
    finger_down(190, 415);
    finger_move(198, 250);
    finger_move(305, 125);
    step(160);
    finger_up();
    step(700);
    assert_dice("d6");
    pick_one(-1);
    assert_dice("d4");
    finger_down(240, 290);
    finger_move(240, 225); // Shorter than half a card, with no fling on release.
    step(160);
    finger_up();
    step(700);
    assert_dice("d6");
    pick_one(-1);
    flick_picker(1);
    unsigned after_flick = picker_index();
    assert(after_flick >= DICE_D8);
    printf("picker: fast upward flick from d4 reached %s\n", dice_catalog[after_flick].label);
    // Stop a moving picker with the same stationary contact normally used
    // for a roll. No RNG words are available for this contact.
    release_flick(-1);
    assert(lv_obj_is_scrolling(lv_obj_get_child(dice_screen, 0)));
    tap(240, 275);
    step(1000);
    assert(lv_screen_active() == dice_screen);
    for (unsigned i = 0; picker_index() != DICE_D20 && i < DICE_COUNT; ++i) flick_picker(1);
    flick_picker(1);
    assert_dice("d20");
    assert_resting_box();

    swipe(145, 240, 350, 279);
    assert_fresh();
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "d20");
    swipe(100, 240, 320, 240);
    reset_tracker();
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "d20");
    for (unsigned i = 0; picker_index() != DICE_COIN && i < DICE_COUNT; ++i) flick_picker(-1);
    flick_picker(-1);
    assert_dice("Coin");
    pick_one(1);
    assert_dice("d4");
    reboot();
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "Coin");
    swipe(150, 240, 330, 250);
    assert_fresh();
}

static void capture_coin_flip(void)
{
    // Save the real animation frame with the least projected area. This
    // picks the edge-on instant independently of the animation's timing.
    lv_refr_now(display);
    uint16_t floor_rows[MTG_SCREEN_SIZE][4];
    for (int y = 0; y < MTG_SCREEN_SIZE; ++y)
        memcpy(floor_rows[y], &framebuffer[y * MTG_SCREEN_SIZE + 88], sizeof(floor_rows[y]));
    unsigned face = object_ink(floor_rows), smallest = face;
    uint16_t *edge_frame = malloc(sizeof(framebuffer));
    assert(edge_frame);
    for (unsigned ms = 20; ms <= DICE_ROLL_DURATION_MS; ms += 20) {
        step(20);
        unsigned area = object_ink(floor_rows);
        if (area < smallest) {
            smallest = area;
            memcpy(edge_frame, framebuffer, sizeof(framebuffer));
        }
    }
    assert(smallest < face / 2);
    screenshot_pixels("dice-coin-edge.ppm", edge_frame);
    free(edge_frame);
}

static void test_full_dice_set(void)
{
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "Coin");
    unsigned outcomes = 0;
    for (unsigned i = 0; i < DICE_COUNT; ++i) {
        const dice_shape_t *shape = &dice_catalog[i];
        if (i) pick_one(1);
        assert_dice(shape->label);
        assert_resting_box();
        for (unsigned face = 1; face <= shape->outcome_count; ++face) {
            tap_roll(shape->outcome_count, face);
            if (i == DICE_COIN && face == 2) capture_coin_flip();
            step(DICE_ROLL_DURATION_MS + 120);
            if (i == DICE_D6) assert(rendered_d6_number() == face);
            char name[48];
            snprintf(name, sizeof(name), "dice-%s-%02u.ppm", shape->label, face);
            screenshot(name);
            lv_area_t mark = mark_bounds(&piece_window, result_ink());
            assert(lv_area_get_height(&mark) >= 16);
            ++outcomes;
        }

        // Same selected outcome and same landing variation must give the
        // same complete framebuffer through the touch and IMU entry points.
        static uint16_t tapped[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
        memcpy(tapped, framebuffer, sizeof(tapped));
        move_board(0, 0, 1, 700);
        supply_throw(shape->outcome_count, shape->outcome_count, 0x8f3b5611u * shape->outcome_count);
        shake_board(4);
        move_board(0, 0, 1, 1800);
        lv_refr_now(display);
        assert(next_word == 3 && !memcmp(tapped, framebuffer, sizeof(tapped)));
    }
    assert(outcomes == 62);
    swipe(160, 240, 350, 240);
    assert_fresh();
}

static void test_merfolk_d20_round_trip(void)
{
    reboot();
    assert_fresh();
    press_edit(QUANTITY);
    select_suggestion("Merfolk");
    for (unsigned i = 0; i < 3; ++i) tap_panel(QUANTITY, 38, 40);
    press_edit(ABILITIES);
    select_suggestion("Flying");
    focus(STATS);
    tap_panel(STATS, 40, 35);
    tap_panel(STATS, 40, 35);
    assert_stats(2, 2);
    assert_label_shown(panel(QUANTITY), "×3", true);
    assert_label_shown(panel(ABILITIES), "Flying", true);
    tracker_record_t original = tracker.active;

    swipe_to_dice(panel_point(STATS, 60, 50), "Coin");
    for (unsigned i = 1; i < DICE_COUNT; ++i) pick_one(1);
    assert_dice("d20");
    tap_roll(20, 20);  // Level 1 g sensor input throughout the tap.
    press_side(1150);
    assert(lv_screen_active() == settings_screen && !imu.active);
    press("Done");
    assert_dice("d20");
    swipe(145, 240, 350, 279);
    assert(section_expanded(STATS) && !memcmp(&original, &tracker.active, sizeof(original)));
    assert_section_contents();
    assert_stats(2, 2);
    assert_label_shown(panel(QUANTITY), "×3", true);
    assert_label_shown(panel(ABILITIES), "Flying", true);

    swipe_to_dice(panel_point(STATS, 60, 50), "d20");
    tap_roll(20, 17);
    step(200);
    finger_down(145, 240);
    finger_move(350, 255);
    assert(last_flushed_screen == dice_screen);
    touching = false;
    uint32_t released = lv_tick_get();
    uint32_t page_delay = 0;
    // Sample the real input handler and display refresh with 1 ms virtual ticks.
    // Bound the test below the remaining flight time to catch a blocked input loop.
    while (last_flushed_screen != play_screen && lv_tick_elaps(released) < 300) {
        lv_tick_inc(1);
        lv_timer_handler();
        if (!page_delay && lv_screen_active() == play_screen) page_delay = lv_tick_elaps(released);
    }
    assert(page_delay && last_flushed_screen == play_screen);
    printf("airborne d20: release to Tracker %u ms, first Tracker flush %u ms (native LVGL clock)\n",
           (unsigned)page_delay, (unsigned)lv_tick_elaps(released));
    assert(section_expanded(STATS) && !memcmp(&original, &tracker.active, sizeof(original)));
    reset_tracker();
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "d20");
    reboot();
    assert_fresh();
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "Coin");
    swipe(145, 240, 350, 240);
    assert_fresh();
}

static void test_catalog_name_and_wide_values(void)
{
    press_edit(QUANTITY);
    assert(!button("Custom"));
    select_suggestion("Merfolk");
    assert(!strcmp(tracker.active.name, "Merfolk") && section_edit(QUANTITY));
    assert_section_contents();
    assert_stats(0, 0);
    // Seed numeric boundaries to avoid billions of pointer interactions.
    tracker.active.quantity = INT32_MAX;
    tracker_set_base_stats(&tracker.active, INT32_MIN, INT32_MAX);
    focus(STATS);
    assert_stats(INT32_MIN, INT32_MAX);
    press_edit(STATS);
    swipe(140, 140, 140, 300);
    swipe(340, 300, 340, 140);
    assert(label_on(play_screen, "-2147483648/2147483647"));
    assert_editor_actions(false, false);
    press("Back");
    drag_panel(STATS, 20, 40, 75, 700);
    drag_panel(STATS, 45, 70, 35, 700);
    assert_stats((int64_t)INT32_MIN - 10, (int64_t)INT32_MAX + 10);
    focus(QUANTITY);
    tap_panel(QUANTITY, 38, 40);
    assert(quantity_font(INT32_MAX));
    assert_stats((int64_t)INT32_MIN - 10, (int64_t)INT32_MAX + 10);
    assert_inside_display(label_on(panel(STATS), "-2147483658/2147483657"));
    screenshot("sections-wide.ppm");
    reset_tracker();
}

static unsigned fixture_action(const vocabulary_t *entry)
{
    return entry->actions;
}

static const char *fixture_result;
static const char *fixture_select(const vocabulary_t *entry, unsigned action)
{
    assert(action == VOC_CREATURE);
    fixture_result = entry->name;
    return NULL;
}

typedef struct {
    number_picker_result_t result;
    int32_t value;
    unsigned calls;
} picker_result_t;

static void capture_picker_result(number_picker_result_t result, int32_t value, void *context)
{
    picker_result_t *capture = context;
    capture->result = result;
    capture->value = value;
    ++capture->calls;
}

static void test_standalone_number_picker(void)
{
    lv_obj_t *test = mtg_screen_create();
    lv_screen_load(test);
    picker_result_t capture = {0};
    number_picker_config_t config = {
        .title = "Adjustment", .confirm_label = "Apply",
        .minimum = INT32_MIN, .maximum = 5, .initial = INT32_MIN + 4,
        .on_result = capture_picker_result, .context = &capture
    };
    lv_obj_t *short_panel = lv_obj_create(test);
    lv_obj_set_size(short_panel, lv_pct(100), MTG_MIN_TOUCH);
    lv_obj_t *original = lv_label_create(short_panel);
    assert(!number_picker_open(short_panel, &config));
    assert(lv_obj_get_child_count(short_panel) == 1 && lv_obj_get_child(short_panel, 0) == original);

    assert(number_picker_open(test, &config));
    finger_down(240, 300);
    step(900);
    finger_up();
    assert(label_on(test, "-2147483648") && capture.calls == 0);
    press("Apply");
    assert(capture.calls == 1 && capture.result == NUMBER_PICKER_CONFIRM && capture.value == INT32_MIN);

    config.initial = 0;
    assert(number_picker_open(test, &config));
    tap(240, 300);
    press("Cancel");
    assert(capture.calls == 2 && capture.result == NUMBER_PICKER_CANCEL && capture.value == -1);
    lv_screen_load(play_screen);
    lv_obj_delete(test);
}

static void test_keyboard_layout(void)
{
    const vocabulary_t fixture[] = {
        {"Menace", VOC_ABILITY}, {"Merfolk", VOC_CREATURE}, {"Goblin", VOC_CREATURE},
        {"Goblin Warrior", VOC_CREATURE}, {"Rabbit", VOC_CREATURE}, {"Treasure", VOC_QUANTITY}
    };
    keyboard_pool_t pool = {
        .entries = fixture, .count = sizeof(fixture) / sizeof(*fixture), .actions_for = fixture_action
    };
    lv_obj_t *test = mtg_screen_create();
    lv_screen_load(test);
    keyboard_open(test, "Search", pool, fixture_select, NULL);
    lv_obj_update_layout(test);
    int initial_width = lv_obj_get_width(button("R"));
    assert(!button("Q") && !button("E") && !button("Custom"));
    assert(lv_obj_get_width(button("Erase")) == MTG_COUNT_WIDTH);
    keyboard_show_error("Unable to open number picker");
    assert_footer_button("Close");
    assert(lv_obj_get_width(button("Close")) == MTG_COUNT_WIDTH);
    press("Close");
    assert(button("Erase") && !button("Close"));
    assert(lv_obj_has_state(button("Erase"), LV_STATE_DISABLED));
    press("More");
    assert_footer_button("First page");
    press("First page");
    assert(lv_obj_has_state(button("Erase"), LV_STATE_DISABLED));
    press("More");
    assert(button("Goblin") && button("Goblin Warrior"));
    mtg_palette_t palette = mtg_palette();
    assert(lv_color_eq(lv_obj_get_style_text_color(label_on(test, "Search"), 0), palette.title));
    assert(lv_color_eq(lv_obj_get_style_text_color(label_on(test, "Goblin"), 0), palette.action_ink));
    assert(lv_color_eq(lv_obj_get_style_bg_color(button("Goblin"), 0), palette.surface));
    assert(lv_color_eq(lv_obj_get_style_text_color(label_on(test, "R"), 0), palette.text));
    lv_point_t m = center(button("M"));
    finger_down(m.x, m.y);
    step(150);
    assert(button("M") && !button("E"));
    finger_up();
    assert(!strcmp(picker_heading(), "Me") && button("R") && button("N"));
    press("Erase");
    assert(button("E") && !button("M"));
    press("E");
    assert(button("Menace") && button("Merfolk") && !button("E"));
    assert(lv_obj_get_width(button("R")) > initial_width);
    lv_area_t key;
    lv_obj_get_coords(button("R"), &key);
    tap(key.x2 - 3, (key.y1 + key.y2) / 2);
    assert(button("Undo") && button("Merfolk") && !fixture_result);
    lv_area_t result;
    lv_obj_get_coords(button("Merfolk"), &result);
    assert(result.x1 == MTG_PAGE_INSET && result.y1 == MTG_LIST_TOP);
    assert(lv_area_get_width(&result) == MTG_COUNT_WIDTH && lv_area_get_height(&result) == MTG_ACTION_HEIGHT);
    press("Undo");
    assert(button("N") && button("R") && label_on(test, "Me"));
    press("Merfolk");
    assert(fixture_result && !strcmp(fixture_result, "Merfolk"));
    lv_screen_load(play_screen);
    lv_obj_delete(test);
}

static void assert_key_text_fits(lv_obj_t *key, const char *text)
{
    lv_obj_t *label = label_on(key, text);
    assert(label);
    lv_point_t size;
    lv_text_get_size(&size, text, lv_obj_get_style_text_font(label, 0), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
    assert(size.x <= lv_obj_get_width(label) && size.y <= lv_obj_get_height(key));
    assert_inside_display(key);
}

// Verify actual laid-out keys, including the utility row and the keypad zero.
// A blank first cell is allowed only in the last row of the Join keypad.
static void assert_keyboard_grid(lv_obj_t *parent, bool keypad)
{
    lv_obj_update_layout(parent);
    const lv_font_t *face = NULL;
    lv_area_t previous = {0};
    bool started = false;
    mtg_palette_t palette = mtg_palette();
    for (unsigned i = 0; i < lv_obj_get_child_count(parent); ++i) {
        lv_obj_t *key = lv_obj_get_child(parent, i);
        if (!lv_obj_check_type(key, &lv_button_class)) continue;
        lv_area_t area;
        lv_obj_get_coords(key, &area);
        if (parent == lv_screen_active() && (area.y1 < MTG_KEY_TOP || area.y1 >= mtg_action_y(parent, 0)))
            continue;
        lv_obj_t *label = lv_obj_get_child(key, 0);
        const char *text = lv_label_get_text(label);
        assert_key_text_fits(key, text);
        bool disabled = lv_obj_has_state(key, LV_STATE_DISABLED);
        assert(lv_obj_get_style_radius(key, 0) == MTG_KEY_RADIUS);
        assert(lv_color_eq(lv_obj_get_style_bg_color(key, 0), disabled ? palette.background : palette.surface));
        assert(lv_color_eq(lv_obj_get_style_text_color(label, 0), disabled ? palette.muted : palette.text));
        const lv_font_t *font = lv_obj_get_style_text_font(label, 0);
        if (strlen(text) == 1) {
            if (!face) face = font;
            assert(font == face);
        } else assert(font == MTG_FONT_BODY);
        if (!started || area.y1 != previous.y1) {
            if (started) {
                assert(previous.x2 == MTG_SCREEN_SIZE - MTG_KEY_MARGIN - 1);
                assert(area.y1 == previous.y2 + 1 + MTG_KEY_GAP);
            }
            if (keypad && !strcmp(text, "0")) assert(abs(area.x1 + area.x2 + 1 - MTG_SCREEN_SIZE) <= 1);
            else assert(area.x1 == MTG_KEY_MARGIN);
        } else {
            assert(area.x1 == previous.x2 + 1 + MTG_KEY_GAP);
            assert(area.y2 == previous.y2);
        }
        previous = area;
        started = true;
    }
    assert(started && previous.x2 == MTG_SCREEN_SIZE - MTG_KEY_MARGIN - 1);
    assert(previous.y2 + 1 + MTG_KEY_FOOTER_GAP == mtg_action_y(lv_screen_active(), 0));
}

static void assert_letter_grid(bool three_rows)
{
    assert_keyboard_grid(play_screen, false);
    int shortest = INT_MAX, tallest = 0, bottom = 0;
    for (char c = 'A'; c <= 'Z'; ++c) {
        char text[] = {c, 0};
        lv_obj_t *key = button(text);
        if (!key) continue;
        const lv_font_t *font = lv_obj_get_style_text_font(label_on(key, text), 0);
        assert(font->line_height > MTG_FONT_BODY->line_height);
        lv_area_t area;
        lv_obj_get_coords(key, &area);
        shortest = LV_MIN(shortest, lv_area_get_height(&area));
        tallest = LV_MAX(tallest, lv_area_get_height(&area));
        bottom = LV_MAX(bottom, area.y2);
    }
    assert(shortest != INT_MAX && tallest - shortest <= 1);
    if (three_rows) {
        int end = mtg_action_y(play_screen, 0) - MTG_KEY_FOOTER_GAP;
        assert(shortest == (end - MTG_KEY_TOP - 2 * MTG_KEY_GAP) / 3 && bottom == end - 1);
    }
}

static void assert_keyboard_footer(void)
{
    lv_refr_now(display);
    // Verify the heading sits in the standard title band, clear of the results.
    lv_obj_t *title = label_on(play_screen, picker_heading());
    lv_area_t bounds;
    lv_obj_get_coords(title, &bounds);
    assert(abs(bounds.y1 + bounds.y2 + 1 - (2 * MTG_TITLE_TOP + MTG_TITLE_HEIGHT)) <= 1);
    assert(bounds.y2 < MTG_KEY_CONTENT_TOP);
    unsigned pixel = 0;
    while (pixel < MTG_SCREEN_SIZE * MTG_PAGE_TITLE_BOTTOM && framebuffer[pixel] == framebuffer[0]) ++pixel;
    int top = (int)(pixel / MTG_SCREEN_SIZE);
    assert(top >= MTG_TITLE_TOP && top < MTG_PAGE_TITLE_BOTTOM);
    const char *labels[] = {"Cancel", !strcmp(picker_heading(), "Choose name") ? "None" : "Erase"};
    for (unsigned i = 0; i < sizeof(labels) / sizeof(*labels); ++i) {
        lv_obj_t *key = button(labels[i]);
        assert(key);
        lv_area_t area;
        lv_obj_get_coords(key, &area);
        int bottom = MTG_SCREEN_SIZE - 1 - area.y2;
        assert(bottom == MTG_FOOTER_INSET);
        assert_inside_display(key);
    }
}

static void test_catalog_keyboard(void)
{
    assert_fresh();
    press_edit(ABILITIES);
    assert_keyboard_footer();
    assert_letter_grid(true);
    screenshot("keyboard-abilities-initial.ppm");
    press("Cancel");
    press_edit(QUANTITY);
    assert_keyboard_footer();
    assert_letter_grid(true);
    screenshot("keyboard-names-initial.ppm");
    press("G");
    press("O");
    press("B");
    assert(!strcmp(picker_heading(), "Goblin") && button("Goblin") && button("More"));
    assert_key_text_fits(button("Space"), "Space");
    screenshot("keyboard-shared-prefix.ppm");
    press("More");
    press("Erase");
    assert(!strcmp(picker_heading(), "Gob") && button("L") && button("Goblin"));
    press("L");
    assert(!strcmp(picker_heading(), "Goblin"));
    press("Space");
    assert_letter_grid(false);
    press("W");
    press("A");
    press("Goblin Warrior");
    assert(tracker.active.mode == TRACK_CREATURE && !strcmp(tracker.active.name, "Goblin Warrior"));

    press_edit(ABILITIES);
    assert_letter_grid(true);
    press("H");
    press("E");
    press("X");
    assert(!strcmp(picker_heading(), "Hexproof") && button("Hexproof") && button("Hexproof from"));
    press("Erase");
    assert(!strcmp(picker_heading(), "Hex") && button("P"));
    press("P");
    press("Hexproof");
    assert(tracker_find_marker(&tracker.active, "Hexproof", MARK_ABILITY) >= 0);
    reset_tracker();
}

static mtg_theme_id_t theme_named(const char *name)
{
    for (unsigned id = 0; id < MTG_THEME_COUNT; ++id)
        if (!strcmp(mtg_theme_name(id), name)) return id;
    assert(false);
    return MTG_THEME_INVALID;
}

static void open_theme_family(mtg_theme_family_t family)
{
    assert(lv_screen_active() == settings_screen);
    press("Theme");
    mtg_theme_group_t group = mtg_theme_family_group(family);
    if (group != MTG_GROUP_TOP) press(group == MTG_GROUP_MAGIC ? "Magic" : "Color harmonies");
    press(mtg_theme_family_name(family));
}

static void open_theme_row(mtg_theme_id_t id)
{
    lv_obj_t *row = button(mtg_theme_name(id));
    assert(row);
    lv_obj_scroll_to_view(row, LV_ANIM_OFF);
    press(mtg_theme_name(id));
}

static void assert_settings_actions(bool dirty)
{
    const char *leave = dirty ? "Cancel" : "Back";
    // A preview uses its candidate palette even while the game keeps the
    // saved palette. Check its ink against the candidate in assert_preview.
    assert(button(leave) && !button(dirty ? "Back" : "Cancel"));
    assert(lv_obj_get_style_text_font(label_on(button(leave), leave), 0) ==
           mtg_font_face(mtg_font_current(), MTG_ACTION_TEXT));
    assert_footer_button("Save");
    assert_footer_edges(button(leave), button("Save"));
    assert(lv_obj_has_state(button("Save"), LV_STATE_DISABLED) == !dirty);
}

static void assert_preview(mtg_theme_id_t id)
{
    const mtg_palette_t colors = mtg_palette_for(id);
    lv_obj_t *title = label_on(settings_screen, mtg_theme_name(id));
    assert(title && label_on(settings_screen, mtg_theme_detail(id)));
    assert(lv_screen_active() == settings_screen);
    assert(lv_color_eq(lv_obj_get_style_bg_color(settings_screen, 0), colors.background));
    bool dirty = id != device_settings_get().theme_id;
    assert(lv_color_eq(lv_obj_get_style_bg_color(button("Save"), 0), dirty ? colors.accent : colors.background));
    assert_settings_actions(dirty);
    const char *leave = dirty ? "Cancel" : "Back";
    assert(lv_color_eq(lv_obj_get_style_bg_color(button(leave), 0), colors.surface));
    assert(lv_color_eq(lv_obj_get_style_text_color(label_on(button(leave), leave), 0), colors.text));
    assert_inside_display(title);
    assert_inside_display(label_on(settings_screen, mtg_theme_detail(id)));
}

static void test_theme_families(void)
{
    // Installed preferences hold these IDs. New presets may extend the catalog
    // and appear anywhere in the chooser without changing earlier selections.
    static const char *const saved_ids[] = {
        "Forest", "Plains", "Island", "Swamp", "Mountain", "Colorless", "Amber", "Violet",
        "Azorius", "Dimir", "Rakdos", "Gruul", "Selesnya", "Orzhov", "Izzet", "Golgari", "Boros", "Simic",
        "Bant", "Esper", "Grixis", "Jund", "Naya", "Abzan", "Jeskai", "Sultai", "Mardu", "Temur",
        "Lagoon", "Afterglow", "Twilight", "Kingfisher", "Orchid", "Emberglass", "Carnival", "Citrus", "Prism",
        "Blackout Lotus",
    };
    for (unsigned i = 0; i < sizeof(saved_ids) / sizeof(*saved_ids); ++i)
        assert(mtg_theme_valid(i) && !strcmp(mtg_theme_name(i), saved_ids[i]));
    assert(mtg_theme_family_at(MTG_FAMILY_MONO, 8) == MTG_THEME_BLACKOUT_LOTUS);
    assert(mtg_theme_colors(MTG_THEME_BLACKOUT_LOTUS).background == 0);
    bool seen[MTG_THEME_COUNT] = {false};
    press_side(1150);
    assert_footer_button("Done");
    screenshot("settings-menu.ppm");
    for (mtg_theme_family_t family = MTG_FAMILY_MONO; family < MTG_FAMILY_COUNT; ++family) {
        open_theme_family(family);
        if (button("Save")) {
            assert_preview(MTG_THEME_DEFAULT);
            press("Back");
        }
        unsigned size = mtg_theme_family_size(family);
        assert(size && mtg_theme_family_at(family, size) == MTG_THEME_INVALID);
        open_theme_row(mtg_theme_family_at(family, 0));
        for (unsigned i = 0; i < size; ++i) {
            mtg_theme_id_t id = mtg_theme_family_at(family, i);
            assert(id < MTG_THEME_COUNT);
            assert_preview(id);
            seen[id] = true;
            if (!strcmp(mtg_theme_name(id), "Izzet")) screenshot("settings-izzet.ppm");
            if (!strcmp(mtg_theme_name(id), "Grixis")) screenshot("settings-grixis.ppm");
            if (i == 1) {
                // A swipe starting on the confirm button advances exactly one
                // preview. Its release must never select the theme beneath it.
                lv_point_t start = center(button("Save"));
                swipe(start.x, start.y, start.x - 190, start.y);
            } else if (i == 2) {
                lv_point_t start = center(button("Save"));
                finger_down(start.x, start.y);
                for (int dx = 2; dx <= 72; dx += 2) {
                    finger.x = start.x - dx;
                    step(40);
                }
                finger_up();
            } else {
                press(">");
            }
        }
        assert_preview(mtg_theme_family_at(family, 0));
        swipe(100, 130, 320, 130);
        mtg_theme_id_t last = mtg_theme_family_at(family, size - 1);
        assert_preview(last);
        press(last == MTG_THEME_DEFAULT ? "Back" : "Cancel");
        assert(button(mtg_theme_name(last)));
        assert_footer_button("Back");
        assert(device_settings_get().theme_id == MTG_THEME_DEFAULT);
        press("Back");
        if (mtg_theme_family_group(family) != MTG_GROUP_TOP) press("Back");
        press("Back");
    }
    assert(!mtg_theme_valid(MTG_THEME_INVALID));
    for (unsigned i = 0; i < MTG_THEME_COUNT; ++i) {
        assert(mtg_theme_valid(i) && seen[i]);
        for (unsigned j = 0; j < i; ++j)
            assert(strcmp(mtg_theme_name(i), mtg_theme_name(j)));
    }
    press("Done");
}

static void test_settings(void)
{
    assert_fresh();
    test_theme_families();
    // A partly typed keyboard underneath Settings must be restyled in place.
    press_edit(QUANTITY);
    press("G");
    const lv_color_t old_key = lv_obj_get_style_bg_color(button("O"), 0);
    press_side(1150);
    press("Brightness");
    assert_settings_actions(false);
    press("Save");
    assert_settings_actions(false);
    test_panel_error = ESP_FAIL;
    tap(190, 248);
    assert(label_on(settings_screen, "Could not set brightness") && label_on(settings_screen, "100%"));
    assert(test_panel_brightness == 100);
    test_panel_error = ESP_OK;
    finger_down(422, 248);
    finger_move(80, 248);
    assert(test_panel_brightness < 30 && device_settings_get().brightness == 100);
    finger_up();
    test_panel_error = ESP_FAIL;
    press("Cancel");
    assert(button("Save") && label_on(settings_screen, "Could not restore brightness"));
    test_panel_error = ESP_OK;
    press("Cancel");
    assert(test_panel_brightness == 100 && button("Theme"));

    press("Brightness");
    tap(190, 248);
    int dimmed = test_panel_brightness;
    assert(dimmed > 10 && dimmed < 100);
    screenshot("settings-brightness.ppm");
    test_settings_write_error = ESP_FAIL;
    press("Save");
    assert(button("Save") && label_on(settings_screen, "Could not save brightness"));
    assert(device_settings_get().brightness == 100);
    test_settings_write_error = ESP_OK;
    press("Save");
    assert(button("Theme") && device_settings_get().brightness == dimmed);
    press("Brightness");
    tap(420, 248);
    assert(test_panel_brightness > dimmed);
    press_side(180);
    assert(lv_screen_active() == settings_screen && button("Save") && test_panel_brightness > dimmed);
    press("Cancel");
    assert(button("Theme") && button("Done") && test_panel_brightness == dimmed);

    open_theme_family(MTG_FAMILY_GUILDS);
    mtg_theme_id_t izzet = theme_named("Izzet");
    open_theme_row(izzet);
    test_settings_write_error = ESP_FAIL;
    press("Save");
    assert_preview(izzet);
    assert(label_on(settings_screen, "Could not save theme"));
    assert(device_settings_get().theme_id == MTG_THEME_DEFAULT);
    test_settings_write_error = ESP_OK;
    press("Save");
    assert(button("Done") && device_settings_get().theme_id == izzet);
    open_theme_family(MTG_FAMILY_GUILDS);
    assert_preview(izzet);
    press("<");
    press("Cancel");
    press("Back");
    press("Back");
    press("Back");
    press("Done");
    assert(button("O") && !strcmp(picker_heading(), "G"));
    assert(!lv_color_eq(old_key, lv_obj_get_style_bg_color(button("O"), 0)));
    assert(lv_color_eq(lv_obj_get_style_bg_color(play_screen, 0),
                       lv_color_hex(mtg_theme_colors(izzet).background)));
    press("Cancel");
    swipe_to_dice(panel_point(QUANTITY, 65, 50), "Coin");
    assert_wall_shades();
    static uint16_t recolored_coin[160 * 160];
    for (unsigned y = 0; y < 160; ++y)
        memcpy(&recolored_coin[y * 160], &framebuffer[(160 + y) * 480 + 160], 160 * sizeof(uint16_t));
    reboot();
    assert_fresh();
    assert(device_settings_get().theme_id == izzet && test_panel_brightness == dimmed);
    assert(lv_color_eq(lv_obj_get_style_bg_color(play_screen, 0),
                       lv_color_hex(mtg_theme_colors(izzet).background)));
    // A previously cached coin must look exactly like a coin initially
    // rendered with the saved palette after a power cycle.
    swipe_to_dice(panel_point(QUANTITY, 65, 50), "Coin");
    lv_refr_now(display);
    for (unsigned y = 0; y < 160; ++y)
        assert(!memcmp(&recolored_coin[y * 160], &framebuffer[(160 + y) * 480 + 160], 160 * sizeof(uint16_t)));
    // Start with a legacy installation, before its first group-format write.
    // A bad brightness byte must not discard its independently valid theme.
    test_settings_backend_reset();
    nvs_handle_t handle;
    assert(nvs_open("mtg_settings", NVS_READWRITE, &handle) == ESP_OK);
    assert(nvs_set_u8(handle, "brightness", 0) == ESP_OK);
    assert(nvs_set_u8(handle, "theme", izzet) == ESP_OK && nvs_commit(handle) == ESP_OK);
    nvs_close(handle);
    reboot();
    assert(test_panel_brightness == DEVICE_BRIGHTNESS_MAX && device_settings_get().theme_id == izzet);
    assert(!device_settings_apply_brightness(0) && !device_settings_save_theme(MTG_THEME_COUNT));

    // Opening the fallback preview during a read failure isn't a choice.
    // Explicitly selecting Forest must replace Izzet once flash recovers.
    test_settings_read_error = ESP_FAIL;
    reboot();
    test_settings_read_error = ESP_OK;
    press_side(1150);
    open_theme_family(MTG_FAMILY_MONO);
    assert_preview(MTG_THEME_DEFAULT);
    unsigned untouched = test_settings_commits;
    press("Save");
    assert(test_settings_commits == untouched);
    assert_settings_actions(false);
    press("Back");
    open_theme_row(MTG_THEME_DEFAULT);
    assert_settings_actions(true);
    test_settings_write_error = ESP_FAIL;
    press("Save");
    assert(label_on(settings_screen, "Could not save theme"));
    test_settings_write_error = ESP_OK;
    press("Save");
    reboot();
    assert(device_settings_get().theme_id == MTG_THEME_DEFAULT);
    assert(device_settings_save_brightness(45));
    unsigned commits = test_settings_commits;
    assert(device_settings_save_brightness(45) && device_settings_save_theme(MTG_THEME_DEFAULT));
    assert(test_settings_commits == commits);
    test_settings_backend_reset();
    reboot();
}

static unsigned pick(unsigned limit)
{
    return random_step(&input_seed) % limit;
}

static void soak(unsigned contacts)
{
    unsigned visits[5] = {0};
    uint32_t start = lv_tick_get(), seed = input_seed;
    for (unsigned i = 0; i < contacts; ++i) {
        lv_obj_t *active = lv_screen_active();
        unsigned kind = pick(100);
        // Periodically return from dialogs so long runs keep exercising gameplay.
        if (active == quick_screen && kind < 50) {
            if (button("Reset")) press(pick(2) ? "Reset" : "Cancel");
            else press_side(150);
        } else if (active == transfer_screen && kind < 50) {
            if (button("Cancel")) press("Cancel");
            else swipe_from_transfers();
        } else if (active == settings_screen && kind < 20) {
            if (button("Done")) press("Done");
            else if (button("Cancel")) press("Cancel");
            else if (button("Back")) press("Back");
        } else if (kind < 7) {
            press_side(pick(2) ? 1100 : 140);
        } else {
            int x = pick(MTG_SCREEN_SIZE);
            int y = pick(MTG_SCREEN_SIZE);
            finger_down(x, y);
            if (kind < 38) {
                unsigned moves = 1 + pick(5);
                for (unsigned j = 0; j < moves; ++j) {
                    int new_x = finger.x + (int)pick(301) - 150;
                    int new_y = finger.y + (int)pick(301) - 150;
                    finger_move(LV_CLAMP(0, new_x, MTG_SCREEN_SIZE - 1),
                                LV_CLAMP(0, new_y, MTG_SCREEN_SIZE - 1));
                }
            } else if (kind < 54) {
                step(540 + pick(780));
            }
            if (kind < 17) press_side(pick(2) ? 1100 : 140);
            finger_up();
        }
        assert(tracker_valid(&tracker.active));
        active = lv_screen_active();
        // A retained membership can outlive a coordinated radio shutdown.
        bool radio = test_radio_active();
        bool rolling = active == dice_screen || (active == quick_screen && quick_origin == dice_screen);
        assert(host_entropy_active == (rolling && !radio));
        assert(active == play_screen || active == dice_screen ||
               active == settings_screen || active == quick_screen || active == transfer_screen);
        ++visits[active == play_screen ? 0 : active == dice_screen ? 1 : active == settings_screen ? 2 : active == quick_screen ? 3 : 4];
    }
    printf("Seed %u completed %u actions in %u simulated seconds. "
           "Ended on Play %u, Dice %u, Settings %u, Reset %u and Transfers %u times.\n",
           (unsigned)seed, contacts, (unsigned)(lv_tick_elaps(start) / 1000),
           visits[0], visits[1], visits[2], visits[3], visits[4]);
}

static void round_dice_test_area(lv_event_t *event)
{
    lv_area_t *area = lv_event_get_invalidated_area(event);
    area->x1 &= ~1;
    area->y1 &= ~1;
    area->x2 |= 1;
    area->y2 |= 1;
}

static void test_partial_dice_frames(void)
{
    static uint16_t strip[MTG_SCREEN_SIZE * 128];
    static uint16_t snapshot[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    static uint16_t reference[MTG_SCREEN_SIZE * MTG_SCREEN_SIZE];
    reboot();
    lv_display_set_buffers(display, strip, NULL, sizeof(strip), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_add_event_cb(display, round_dice_test_area, LV_EVENT_INVALIDATE_AREA, NULL);
    swipe_to_dice(panel_point(QUANTITY, 60, 30), "Coin");
    unsigned frames = 0;
    for (int kind = 0; kind < DICE_COUNT; ++kind) {
        if (kind) pick_one(1);
        tap_roll(dice_catalog[kind].outcome_count, 2);
        for (unsigned ms = 0; ms < DICE_ROLL_DURATION_MS + 60; ms += 20) {
            unsigned before = flush_count;
            step(20);
            lv_display_refr_timer(lv_display_get_refr_timer(display));
            if (flush_count == before) continue;
            memcpy(snapshot, framebuffer, sizeof(snapshot));
            // Redraw the same pose without clipping or advancing the animation.
            // A missed pixel from either footprint survives in the panel snapshot.
            lv_display_set_buffers(display, reference, NULL, sizeof(reference), LV_DISPLAY_RENDER_MODE_FULL);
            lv_obj_invalidate(lv_screen_active());
            lv_display_refr_timer(lv_display_get_refr_timer(display));
            assert(!memcmp(snapshot, framebuffer, sizeof(snapshot)));
            lv_display_set_buffers(display, strip, NULL, sizeof(strip), LV_DISPLAY_RENDER_MODE_PARTIAL);
            ++frames;
        }
    }
    assert(frames >= DICE_COUNT * 25);
    printf("dice: %u moving and landing frames matched a full repaint pixel-for-pixel\n", frames);
}

#include "ui_rapid_matrix.inc"
#include "ui_quick_matrix.inc"
#include "ui_play_matrix.inc"
#include "ui_settings_matrix.inc"
#include "ui_groups_matrix.inc"
#include "ui_transfers_matrix.inc"
#include "ui_wifi_matrix.inc"
#include "ui_updates_matrix.inc"
#include "ui_manual_matrix.inc"
#include "ui_power_matrix.inc"
#include "ui_battery_matrix.inc"
#include "ui_graphics_matrix.inc"
#ifdef MTG_TEST_THEME_SEEDS
#include "ui_theme_matrix.inc"
#endif
#include "ui_dice_matrix.inc"
#include "ui_timeout_matrix.inc"
#include "ui_radio_matrix.inc"
#ifdef MTG_UI_ALLOC_FAULTS
#include "ui_alloc_matrix.inc"
#endif

int main(int argc, char **argv)
{
    lv_init();
    if (argc == 2 && (!strncmp(argv[1], "--matrix-", 9) || !strcmp(argv[1], "--emit-device-tour"))) {
        matrix_run = true;
        audit_graphics = !strcmp(argv[1], "--matrix-graphics") || !strcmp(argv[1], "--matrix-graphics-swapped");
        compare_swapped = !strcmp(argv[1], "--matrix-graphics-swapped") ||
                          !strcmp(argv[1], "--matrix-dice-swapped") || !strcmp(argv[1], "--matrix-updates-swapped");
        app_main();
        step(100);
        if (audit_graphics) test_graphics_matrix();
#ifdef MTG_TEST_THEME_SEEDS
        else if (!strcmp(argv[1], "--matrix-theme")) test_theme_matrix();
#endif
#ifdef MTG_UI_ALLOC_FAULTS
        else if (!strcmp(argv[1], "--matrix-alloc")) test_alloc_matrix();
#endif
        else if (!strcmp(argv[1], "--matrix-timeout")) test_timeout_matrix();
        else if (!strcmp(argv[1], "--matrix-quick")) test_quick_matrix();
        else if (!strcmp(argv[1], "--matrix-play")) test_play_matrix();
        else if (!strcmp(argv[1], "--matrix-settings")) test_settings_matrix();
        else if (!strcmp(argv[1], "--matrix-groups")) test_groups_matrix();
        else if (!strcmp(argv[1], "--matrix-wifi")) test_wifi_matrix();
        else if (!strcmp(argv[1], "--matrix-transfers")) test_transfers_matrix();
        else if (!strcmp(argv[1], "--matrix-radio")) test_radio_matrix();
        else if (!strcmp(argv[1], "--matrix-battery")) test_battery_matrix();
        else if (!strcmp(argv[1], "--matrix-updates") || !strcmp(argv[1], "--matrix-updates-swapped"))
            test_updates_matrix();
        else if (!strcmp(argv[1], "--matrix-power")) test_power_matrix();
        else if (!strcmp(argv[1], "--matrix-manual")) test_manual_matrix();
        else if (!strcmp(argv[1], "--matrix-dice") || !strcmp(argv[1], "--matrix-dice-swapped")) test_dice_matrix();
        else if (!strcmp(argv[1], "--matrix-rapid") || !strcmp(argv[1], "--emit-device-tour"))
            test_rapid_matrix(!strcmp(argv[1], "--emit-device-tour"));
        else return 2;
        lv_deinit();
        return 0;
    }
    if (argc == 4 && strcmp(argv[1], "--soak") == 0) {
        input_seed = (uint32_t)strtoul(argv[2], NULL, 0);
        roll_seed = 991;
        assert(input_seed != 0);
        soak_mode = true;
        lv_tick_inc(UINT32_MAX - 20000); // Exercise timer wrap during normal input.
        app_main();
        step(100);
        soak((unsigned)strtoul(argv[3], NULL, 0));
        lv_deinit();
        return 0;
    }
    compare_swapped = argc == 2 && !strcmp(argv[1], "--compare-swapped");
    assert(argc == 1 || compare_swapped);
    before_touch_attach = exercise_key_without_touch;
    app_main();
    before_touch_attach = NULL;
    assert(!adapter_locked && lv_screen_active() == quick_screen);
    press("Cancel"); // The first recovered contact works in the open dialog.
    assert(last_flushed_screen == play_screen && lv_screen_active() == play_screen);
    step(100);
    test_page_preview_cache();
    test_shutdown_key();
    test_settings();
    test_keyboard_layout();
    test_catalog_keyboard();
    test_standalone_number_picker();
    test_quantity();
    test_section_activation();
    test_section_swipes();
    test_hidden_section_navigation();
    test_section_edit_controls();
    test_stat_flags();
    test_ability_flags();
    test_hide_name();
    test_collapsed_abilities();
    test_full_ability_summary();
    test_base_stats_editor();
    test_stat_counter_editor();
    test_numbered_abilities();
    test_catalog_name_and_wide_values();
    test_paper_and_creature();
    test_treasure_and_side_button();
    test_section_title_styles();
    test_dice_navigation();
    test_landing_orientations();
    test_d6_screen();
    test_shake_screen();
    test_dice_roll_failure();
    test_dice_picker();
    test_full_dice_set();
    test_merfolk_d20_round_trip();
    test_horizontal_pager();
    test_interrupted_page_swipes();
    test_partial_dice_frames();
    lv_deinit();
    puts("native LVGL: keyboard layout, shared-prefix completion and Erase, numbered abilities, counters, pencils, section navigation, gestures, reset, Settings and Dice passed");
    printf("settings: all %u theme previews, browsing, live brightness, cancel, save failure, keyboard restoration and reboot passed\n", MTG_THEME_COUNT);
    puts("d6: all six rendered numerals, stable landings, swipe isolation and mid-roll return passed");
    puts("pager: two live pages under the finger, reversal, flick, no overscroll, axis lock and side-key interruption passed");
    puts("shake UI: continuous shakes, rearm, set-down, Settings return, touch isolation, sensor lifecycle and tap fallback passed");
    puts("picker: full-screen trays, four walls, shadow-free artwork, end stops, momentum, steady heading, all 62 landings and matched tap/shake frames passed");
}
