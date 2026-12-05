#include "transfer_ui.h"
#include "device_settings.h"
#include "device_power.h"
#include "number_picker.h"
#include "play_gesture.h"
#include "page_slide.h"
#include "play_markers.h"
#include "board_diagnostics.h"
#include "ui_theme.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum { PICK, QUANTITY, STATUS, HISTORY };
enum { NOTICE_HEIGHT = 2 * MTG_CAPTION_HEIGHT };
static lv_obj_t *screen, *list;
static int page, scroll_y;
static bool blocked;
static lv_event_cb_t open_play, open_power;
static uint32_t generation;
static unsigned editing;
static counter_list_t available, draft;
static const char *notice;
static void draw(void);

enum { SELECT_PAIR, SELECT_ALL, CLEAR_SELECTION, SELECTION_ACTIONS };
static struct {
    mtg_label_box_t title;
    lv_obj_t *buttons[SELECTION_ACTIONS];
    lv_event_cb_t close;
} quick;

// Keep only handles. The service owns the lists and validates their lifetime.
// A dismissed offer can still be opened locally on Transfers.
static struct {
    lv_obj_t *panel, *rows;
    uint8_t font;
    transfer_key_t queue[GROUP_PEERS], dismissed[GROUP_PEERS], shown;
    unsigned count;
    uint64_t group, object;
    uint32_t generation;
    bool claiming, storage_error, uncertain, painted;
    transfer_phase_t phase;
    const char *error, *shown_error;
} inbox;

static void refresh_inbox(transfer_t *t);

static const char *message(transfer_result_t result)
{
    switch (result) {
    case TX_OK: return NULL;
    case TX_STACK: return "Separate one creature from\nthe stack to move counters.";
    case TX_FULL: return "No room for the\nwhole selection.";
    case TX_BUSY: return "Finish the current\ntransfer first.";
    case TX_STORAGE: return "Could not save. Check the\ntransfer status and retry.";
    case TX_NO_GROUP: return "Join a group in Settings first.";
    case TX_ALREADY_ACCEPTED: return "Already accepted. Waiting for\ndelivery confirmation.";
    default: return "This selection is\nno longer available.";
    }
}

static void done(lv_event_t *event)
{
    (void)event;
    if (transfer_locked(device_transfers())) return;
    page = PICK;
    notice = NULL;
    draw();
}

static void cancel(lv_event_t *event)
{
    (void)event;
    transfer_t *t = device_transfers();
    transfer_result_t result = transfer_cancel(t);
    // A receipt can arrive while the finger is still on Cancel. In that
    // case show the completed delivery status instead of a pending notice.
    notice = result == TX_ALREADY_ACCEPTED && t->saved.phase == TRANSFER_SENT
        ? NULL : message(result);
    draw();
}

static void send(lv_event_t *event)
{
    (void)event;
    if (!device_wireless_enabled()) return;
    notice = message(transfer_send(device_transfers(), &draft));
    if (!notice) {
        draft.used = 0;
        page = STATUS;
    }
    draw();
}

static void history(lv_event_t *event)
{
    (void)event;
    scroll_y = lv_obj_get_scroll_y(list);
    page = HISTORY;
    notice = NULL;
    draw();
}

// Keep selections by name. Receiving can insert a new inventory row ahead
// of a draft, including while its quantity editor is still open.
static unsigned selected(const char *name)
{
    unsigned i = 0;
    while (i < draft.used && strcmp(draft.items[i].name, name)) ++i;
    return i;
}

static void select_amount(const counter_item_t *item, uint32_t amount)
{
    unsigned i = selected(item->name);
    if (amount) {
        if (i == draft.used) draft.items[draft.used++] = *item;
        draft.items[i].amount = amount;
    } else if (i < draft.used) {
        draft.items[i] = draft.items[--draft.used];
    }
}

static void set_amount(number_picker_result_t result, int32_t value, void *context)
{
    (void)context;
    board_diagnostics_page(DIAG_TRANSFERS);
    if (result == NUMBER_PICKER_CONFIRM) select_amount(&available.items[editing], value);
    page = PICK;
    draw();
}

static void choose(lv_event_t *event)
{
    editing = (uintptr_t)lv_event_get_user_data(event);
    const counter_item_t *item = &available.items[editing];
    unsigned i = selected(item->name);
    scroll_y = lv_obj_get_scroll_y(list);
    notice = NULL;
    if (item->amount == 1) {
        select_amount(item, i == draft.used);
    } else {
        number_picker_config_t config = {
            .title = item->name, .confirm_label = "Accept",
            .minimum = 0, .maximum = item->amount,
            .initial = i < draft.used ? draft.items[i].amount : 1,
            .on_result = set_amount,
        };
        if (number_picker_open(screen, &config)) {
            page = QUANTITY;
            return;
        }
        notice = "Could not open the\nnumber picker.";
    }
    draw();
}

static const char *status(transfer_phase_t phase)
{
    switch (phase) {
    case TRANSFER_OFFERING: return "Tap Receive on the tracker\nthat should get the counters.";
    case TRANSFER_CLAIMING: return "Waiting for the sender.\nThe outcome is unknown.";
    case TRANSFER_ACCEPTED: return "Accepted. Waiting for\ndelivery confirmation.";
    case TRANSFER_CREDITED: return "Counters received. Waiting\nfor the sender to confirm.";
    case TRANSFER_SENT: return "Accepted and delivered.";
    case TRANSFER_RECEIVED: return "Counters received.";
    case TRANSFER_CANCELLED: return "Cancelled.\nNo counters moved.";
    case TRANSFER_DECLINED: return "Offer closed.\nNo counters received.";
    default: return "No transfer pending.";
    }
}

// Marker rows reserve a scrollbar gutter on both sides. Align their visible
// edges with the footer on the transfer page and in incoming offers.
static lv_obj_t *transfer_rows(lv_obj_t *parent, int bottom)
{
    int width = lv_obj_get_content_width(parent);
    int inset = mtg_action_inset(width) - MTG_LIST_GUTTER;
    lv_obj_t *rows = mtg_action_list(parent, inset, MTG_LIST_TOP, width - 2 * inset,
                                    bottom - MTG_ROW_GAP - MTG_LIST_TOP);
    mtg_fade_scroll_edges(rows);
    return rows;
}

static unsigned summary(lv_obj_t *rows, const counter_list_t *items)
{
    int width = lv_obj_get_style_width(rows, 0);
    for (unsigned i = 0; i < items->used; ++i) {
        const counter_item_t *item = &items->items[i];
        play_counter_row(rows, i, width, item->name, item->amount, 0, NULL, 0);
    }
    return items->used;
}

static const char *pending_status(const transfer_t *t)
{
    if (t->uncertain) return "Restart to check the\nsaved decision.";
    if (t->storage_error && transfer_locked(t))
        return "Storage error. Still waiting.\nKeep both trackers connected.";
    return status(t->saved.phase);
}

static void dismiss(lv_event_t *event)
{
    (void)event;
    transfer_t *t = device_transfers();
    // Keep one dismissal per sender. Never evict another live dismissal
    // when a sender repeatedly offers a different selection.
    if (transfer_offer_selection(t, &inbox.shown)) {
        unsigned slot = 0;
        for (unsigned i = 0; i < GROUP_PEERS; ++i) {
            const transfer_key_t *old = &inbox.dismissed[i];
            if (old->sender == inbox.shown.sender) { slot = i; break; }
            bool live = false;
            for (unsigned j = 0; j < inbox.count; ++j)
                if (transfer_same_offer(old, &inbox.queue[j])) live = true;
            if (!live) slot = i;
        }
        inbox.dismissed[slot] = inbox.shown;
    }
    refresh_inbox(t);
}

static void receive(lv_event_t *event)
{
    (void)event;
    transfer_t *t = device_transfers();
    if (!device_wireless_enabled()) return;
    // Use the full key we displayed, even if the slot was reused mid-touch.
    transfer_result_t result = transfer_claim(t, &inbox.shown);
    inbox.claiming = result == TX_OK || t->uncertain;
    inbox.error = message(result);
    refresh_inbox(t);
}

static void show_offer(transfer_t *t, const counter_list_t *items, bool refit)
{
    int scroll = refit ? lv_obj_get_scroll_y(inbox.rows) : 0;
    // Keep the underlying screen loaded. Dice can finish its original roll,
    // and Settings, keyboard and numeric drafts retain their actual widgets.
    if (!inbox.panel) page_slide_interrupt();
    inbox.panel = mtg_overlay_prepare(inbox.panel, &inbox.painted);
    if (!inbox.panel) return;
    lv_obj_t *panel = inbox.panel;
    int bottom = mtg_action_y(panel, 0);
    char identity[40];
    snprintf(identity, sizeof(identity), "From %012" PRIX64, inbox.shown.sender);
    mtg_page_heading(panel, identity);
    if (!inbox.claiming) {
        lv_obj_t *hide = mtg_overlay_action(panel, "Dismiss", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, &inbox.painted);
        lv_obj_t *claim = mtg_overlay_action(panel, "Receive", MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, &inbox.painted);
        play_gesture_on_button(hide, dismiss, 0);
        play_gesture_on_button(claim, receive, 0);
    }
    const char *hint = inbox.claiming ? pending_status(t) : inbox.error;
    if (hint) {
        bottom = inbox.claiming ? mtg_footer_y(lv_obj_get_content_height(panel), NOTICE_HEIGHT)
                                : bottom - NOTICE_HEIGHT - MTG_ROW_GAP;
        mtg_page_caption(panel, bottom, NOTICE_HEIGHT, MTG_CAPTION, hint);
    }
    inbox.rows = transfer_rows(panel, bottom);
    play_marker_list_fit(inbox.rows, items ? summary(inbox.rows, items) : 0);
    lv_obj_update_layout(panel);
    if (scroll) lv_obj_scroll_to_y(inbox.rows, scroll, LV_ANIM_OFF);
    inbox.font = mtg_font_current();
    inbox.shown_error = inbox.error;
    inbox.phase = t->saved.phase;
    inbox.uncertain = t->uncertain;
    inbox.storage_error = t->storage_error;
}

static transfer_key_t *dismissed(const transfer_key_t *key)
{
    for (unsigned i = 0; i < GROUP_PEERS; ++i)
        if (transfer_same_offer(&inbox.dismissed[i], key)) return &inbox.dismissed[i];
    return NULL;
}

static void sync_queue(const transfer_t *t)
{
    if (inbox.group != t->observed_group || inbox.object != t->saved.object) {
        inbox.group = t->observed_group;
        inbox.object = t->saved.object;
        memset(inbox.dismissed, 0, sizeof(inbox.dismissed));
    }
    // Compact in place before appending newly confirmed handles. Slot reuse,
    // unrelated beacons and late fragments cannot reorder a visible offer.
    unsigned n = 0;
    for (unsigned i = 0; i < inbox.count; ++i)
        if (transfer_offer_selection(t, &inbox.queue[i])) inbox.queue[n++] = inbox.queue[i];
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        const transfer_offer_t *o = &t->offers[i];
        if (!o->ready) continue;
        unsigned j = 0;
        while (j < n && !transfer_same_key(&inbox.queue[j], &o->key)) ++j;
        if (j == n) inbox.queue[n++] = o->key;
    }
    inbox.count = n;
    inbox.generation = t->generation;
}

static void refresh_inbox(transfer_t *t)
{
    if (inbox.generation != t->generation) sync_queue(t);
    bool refit = inbox.panel && inbox.font != mtg_font_current() && !mtg_input_pressed();
    if (inbox.claiming && (transfer_locked(t) || t->uncertain)) {
        if (inbox.phase != t->saved.phase || inbox.uncertain != t->uncertain ||
            inbox.storage_error != t->storage_error || refit)
            show_offer(t, t->uncertain && !transfer_locked(t)
                       ? transfer_offer_selection(t, &inbox.shown) : &t->saved.selection, refit);
        return;
    }
    // Never replace the actions under a held finger. An obsolete release
    // cannot claim anything because the service revalidates the shown key.
    if (inbox.panel && mtg_input_pressed()) return;
    inbox.claiming = false;
    if (!transfer_locked(t) && !t->uncertain) {
        for (unsigned i = 0; i < inbox.count; ++i) {
            transfer_key_t *key = &inbox.queue[i];
            if (dismissed(key)) continue;
            bool same = inbox.panel && transfer_same_key(key, &inbox.shown);
            if (same && inbox.error == inbox.shown_error && !refit) return;
            if (!same) inbox.error = NULL;
            inbox.shown = *key;
            show_offer(t, transfer_offer_selection(t, key), same && refit);
            return;
        }
    }
    if (inbox.panel) {
        lv_obj_delete(inbox.panel);
        inbox.panel = NULL;
    }
}

static void review(lv_event_t *event)
{
    unsigned i = (uintptr_t)lv_event_get_user_data(event);
    transfer_t *t = device_transfers();
    if (generation != t->generation || !t->offers[i].ready) return;
    transfer_key_t *key = dismissed(&t->offers[i].key);
    if (key) *key = (transfer_key_t){0};
    refresh_inbox(t);
}

static lv_obj_t *footer(const char *text, mtg_action_style_t style, lv_event_cb_t cb)
{
    lv_obj_t *button = mtg_footer_action(screen, text, MTG_SLOT_FULL, style, NULL, 0);
    // Save in the Power shortcut can uncover Send with a selection intact.
    if (cb == send) mtg_separate_taps(button);
    play_gesture_on_button(button, cb, 0);
    return button;
}

static unsigned choices(const transfer_t *t, const char **hint)
{
    int width = lv_obj_get_style_width(list, 0);
    unsigned count = 0;
    counter_inventory(&t->model->active, &available);
    for (unsigned i = 0; i < available.used; ++i) {
        const counter_item_t *item = &available.items[i];
        unsigned j = selected(item->name);
        play_counter_row(list, count++, width, item->name, item->amount,
                         j < draft.used ? draft.items[j].amount : 0, choose, i);
    }
    *hint = count ? "Tap a counter to select it." : "No counters to send.\nWaiting for offers.";
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        if (!t->offers[i].ready) continue;
        char label[40];
        snprintf(label, sizeof(label), "Offer from %012" PRIX64, t->offers[i].key.sender);
        play_marker_row(list, count++, width, label, MTG_ACTION_PLAIN, review, i);
    }
    if (t->saved.phase != TRANSFER_IDLE)
        play_marker_row(list, count++, width, "Last transfer", MTG_ACTION_PLAIN, history, 0);
    if (draft.used) {
        static char total[64];
        uint64_t amount = 0;
        for (unsigned i = 0; i < draft.used; ++i) amount += draft.items[i].amount;
        snprintf(total, sizeof(total), "%" PRIu64 " %s selected", amount, amount == 1 ? "counter" : "counters");
        *hint = total;
    }
    if (!transfer_has_group(t)) *hint = message(TX_NO_GROUP);
    lv_obj_t *button = footer("Send", MTG_ACTION_PRIMARY, send);
    if (!draft.used || !transfer_has_group(t)) {
        mtg_button_disable(button);
        lv_obj_set_clickable(button, false);
    }
    return count;
}

static void wireless_off(void)
{
    const group_saved_t *saved = &device_group()->saved;
    mtg_page_heading(screen, "Transfers");
    if (saved->id) {
        char member[GROUP_NAME_MAX + sizeof("Member of ")];
        snprintf(member, sizeof(member), "Member of %s", saved->name);
        mtg_page_caption(screen, MTG_PAGE_TITLE_BOTTOM, MTG_CAPTION_HEIGHT, MTG_CAPTION, member);
    }
    mtg_status_message(screen, "Wireless is off.",
                       "Counter transfers are paused.\nYour counters stay here.\n"
                       "Turn wireless on in Power\nto resume transfers.");
    lv_obj_t *play = mtg_footer_action(screen, "Play", MTG_SLOT_LEFT, MTG_ACTION_PLAIN, NULL, 0);
    lv_obj_t *power = mtg_footer_action(screen, "Open Power", MTG_SLOT_RIGHT, MTG_ACTION_PRIMARY, NULL, 0);
    play_gesture_on_button(play, open_play, 0);
    play_gesture_on_button(power, open_power, 0);
}

static void draw(void)
{
    page_slide_invalidate_page(screen);
    transfer_t *t = device_transfers();
    generation = t ? t->generation : 0;
    lv_obj_clean(screen);
    list = NULL;
    blocked = !device_wireless_enabled() && !transfer_locked(t) && !(t && t->uncertain);
    if (blocked) {
        wireless_off();
        return;
    }
    int hint_y = mtg_action_y(screen, 0) - NOTICE_HEIGHT - MTG_ROW_GAP;
    char identity[48];
    const char *title = "Transfers", *hint;
    unsigned count = 0;
    list = transfer_rows(screen, hint_y);
    if (t && t->uncertain) {
        title = "Outcome unknown";
        if (transfer_locked(t)) count = summary(list, &t->saved.selection);
        hint = pending_status(t);
        notice = NULL;
    } else if (!t) {
        hint = "Transfer storage unavailable.\nRestart to check the result.";
    } else if (page == PICK) {
        count = choices(t, &hint);
    } else {
        transfer_phase_t phase = t->saved.phase;
        title = page == HISTORY ? "Last transfer" : "Transfer status";
        hint = pending_status(t);
        count = summary(list, &t->saved.selection);
        if (phase == TRANSFER_OFFERING || phase == TRANSFER_ACCEPTED) {
            snprintf(identity, sizeof(identity), "From %012" PRIX64, t->saved.key.sender);
            title = identity;
            // An accepted transfer cannot be withdrawn. The service retries
            // delivery until the receipt arrives, even after a restart.
            if (phase == TRANSFER_OFFERING) footer("Cancel", MTG_ACTION_PLAIN, cancel);
        } else if (!transfer_locked(t)) {
            footer(page == HISTORY ? "Back" : "Done", MTG_ACTION_PLAIN, done);
        }
    }
    if (play_marker_list_fit(list, count)) {
        play_gesture_enable(list);
        if (page == PICK) lv_obj_scroll_to_y(list, scroll_y, LV_ANIM_OFF);
    }
    mtg_page_heading(screen, title);
    mtg_page_caption(screen, hint_y, NOTICE_HEIGHT, MTG_CAPTION, notice ? notice : hint);
    lv_obj_update_layout(screen);
}

lv_obj_t *transfer_ui_create(lv_event_cb_t play, lv_event_cb_t power)
{
    open_play = play;
    open_power = power;
    memset(&inbox, 0, sizeof(inbox));
    screen = mtg_screen_create();
    play_gesture_enable(screen);
    return screen;
}

bool transfer_ui_overlay_active(void)
{
    return inbox.panel != NULL;
}

bool transfer_ui_can_leave(void)
{
    transfer_t *t = device_transfers();
    return page != QUANTITY && !transfer_locked(t) && !(t && t->uncertain);
}

bool transfer_ui_can_quick(void)
{
    transfer_t *t = device_transfers();
    return page == PICK && transfer_has_group(t) && device_wireless_enabled() && transfer_ui_can_leave();
}

static void refresh_quick(void)
{
    bool ready = transfer_ui_can_quick();
    const bool enabled[SELECTION_ACTIONS] = {
        [SELECT_PAIR] = ready && counter_available(&device_transfers()->model->active, "+1/+1"),
        [SELECT_ALL] = ready && available.used,
        [CLEAR_SELECTION] = ready && draft.used,
    };
    for (unsigned i = 0; i < SELECTION_ACTIONS; ++i) {
        lv_obj_set_state(quick.buttons[i], LV_STATE_DISABLED, !enabled[i]);
        lv_obj_set_clickable(quick.buttons[i], enabled[i]);
    }
}

static void quick_select(lv_event_t *event)
{
    if (!transfer_ui_can_quick()) return;
    const tracker_record_t *record = &device_transfers()->model->active;
    // Recheck the live balance. An incoming offer can be accepted over this
    // menu. Each shortcut replaces the entire draft and returns for review.
    switch ((uintptr_t)lv_event_get_user_data(event)) {
    case SELECT_PAIR:
        draft.items[0] = (counter_item_t){.name = "+1/+1", .amount = counter_available(record, "+1/+1")};
        draft.used = draft.items[0].amount != 0;
        break;
    case SELECT_ALL: counter_inventory(record, &draft); break;
    case CLEAR_SELECTION: draft.used = 0; break;
    }
    notice = NULL;
    scroll_y = 0;
    draw();
    quick.close(event);
}

void transfer_ui_quick(lv_obj_t *menu, lv_event_cb_t close)
{
    static const char *const labels[SELECTION_ACTIONS] = {
        [SELECT_PAIR] = "Select all +1/+1",
        [SELECT_ALL] = "Select all counters",
        [CLEAR_SELECTION] = "Clear selection",
    };
    lv_obj_update_layout(menu);
    quick.close = close;
    quick.title = mtg_page_title(menu, "Quick Transfer");
    lv_obj_null_on_delete(&quick.title.label);
    int height = SELECTION_ACTIONS * MTG_ROW_STEP - MTG_ROW_GAP;
    int top = (MTG_PAGE_TITLE_BOTTOM + mtg_action_y(menu, 0) - height) / 2;
    for (int i = 0; i < SELECTION_ACTIONS; ++i)
        quick.buttons[i] = mtg_row_action(menu, labels[i], top + i * MTG_ROW_STEP,
                                          MTG_SLOT_FULL, MTG_ACTION_PLAIN, quick_select, i);
    mtg_footer_action(menu, "Back", MTG_SLOT_FULL, MTG_ACTION_PLAIN, close, 0);
    refresh_quick();
}

void transfer_ui_prepare(void)
{
    transfer_t *t = device_transfers();
    page = transfer_locked(t) ? STATUS : PICK;
    notice = NULL;
    scroll_y = 0;
    draft.used = 0;
    draw();
}

void transfer_ui_refit(void)
{
    if (page == QUANTITY) {
        number_picker_refit(screen);
        return;
    }
    int y = list ? lv_obj_get_scroll_y(list) : 0;
    draw();
    if (list) lv_obj_scroll_to_y(list, y, LV_ANIM_OFF);
    if (quick.title.label) {
        mtg_label_box_refit(&quick.title);
        mtg_refit_actions(lv_obj_get_screen(quick.title.label));
        refresh_quick();
    }
}

void transfer_ui_refresh(void)
{
    transfer_t *t = device_transfers();
    if (!t) return;
    refresh_inbox(t);
    bool change = blocked == device_wireless_enabled();
    bool menu = quick.title.label && lv_screen_active() == lv_obj_get_screen(quick.title.label);
    if ((lv_screen_active() != screen && !menu) ||
        (!change && generation == t->generation) || mtg_input_pressed()) return;
    if (page == QUANTITY) {
        number_picker_set_maximum(screen, counter_available(&t->model->active, available.items[editing].name));
        generation = t->generation;
        return;
    }
    if (page == PICK && list) scroll_y = lv_obj_get_scroll_y(list);
    if (page == STATUS) notice = NULL;
    draw();
    if (menu) refresh_quick();
}
