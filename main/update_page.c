#include "update_page.h"
#include "device_update.h"
#include "play_gesture.h"
#include "transfer_ui.h"
#include "ui_theme.h"
#include "update_ui.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

// The service owns the operation. Only the current visit, its ticket and the
// exact offer the person saw belong to this page.
static struct {
    lv_obj_t *screen, *bar;
    mtg_label_box_t amount;
    lv_event_cb_t back, play, power;
    update_snapshot_t shown;
    uint64_t ticket;
    bool declined, painted;
    const char *notice;
} page;

static void draw(update_snapshot_t v);

static bool can_check(const update_snapshot_t *v)
{
    return v->verified && v->radio && !v->draining && *v->running &&
           (v->state == UPDATE_IDLE || v->state == UPDATE_RESULT ||
            v->state == UPDATE_FAILED || v->state == UPDATE_EXPIRED);
}

static void check(update_snapshot_t v)
{
    if (!can_check(&v)) return;
    uint64_t ticket = device_update_check();
    if (ticket) {
        page.ticket = ticket;
        page.declined = false;
        page.notice = NULL;
    } else page.notice = "Busy. Try again shortly.";
}

void update_page_enter(void)
{
    update_snapshot_t v = device_update_snapshot();
    page.ticket = v.candidate.ticket;
    page.declined = false;
    page.notice = NULL;
    // Let the owner read a background failure before an explicit retry.
    if (v.state != UPDATE_FAILED && !v.failed_trial) check(v);
}

void update_page_leave(void)
{
    device_update_leave(page.ticket);
    page.ticket = 0;
}

static void again(lv_event_t *event)
{
    (void)event;
    check(device_update_snapshot());
    draw(device_update_snapshot());
}

static void decline(lv_event_t *event)
{
    (void)event;
    update_page_leave();
    page.declined = true;
    page.notice = NULL;
    draw(device_update_snapshot());
}

static void download(lv_event_t *event)
{
    (void)event;
    if (!page.painted || transfer_ui_overlay_active() || update_ui_active() || device_update_block_input()) return;
    // Never read a replacement identity from a later worker report on release.
    bool queued = device_update_download(page.shown.candidate);
    update_snapshot_t v = device_update_snapshot();
    if (!queued && v.state == UPDATE_OFFER) {
        // A replacement can have identical visible text. Require a fresh
        // check instead of silently rebinding the same Download button.
        device_update_leave(v.candidate.ticket);
        v = device_update_snapshot();
        page.notice = "Offer changed or unavailable.";
    }
    draw(v);
}

static void revisit(lv_event_t *event)
{
    (void)event;
    if (!update_ui_revisit()) {
        page.notice = "Finish any transfer first.";
        draw(device_update_snapshot());
    }
}

static void footer(const char *left, lv_event_cb_t cancel, const char *right, lv_event_cb_t confirm)
{
    lv_obj_t *back = mtg_footer_action(page.screen, left, right ? MTG_SLOT_LEFT : MTG_SLOT_FULL,
                                       MTG_ACTION_PLAIN, NULL, 0);
    mtg_separate_taps(back);
    play_gesture_on_button(back, cancel, 0);
    if (!right) return;
    mtg_action_style_t style = confirm == page.play ? MTG_ACTION_PLAIN : MTG_ACTION_PRIMARY;
    lv_obj_t *action = mtg_footer_action(page.screen, right, MTG_SLOT_RIGHT, style, NULL, 0);
    mtg_guard_until_drawn(action, &page.painted);
    mtg_separate_taps(action);
    play_gesture_on_button(action, confirm, 0);
    if (confirm == again && !can_check(&page.shown)) mtg_button_disable(action);
}

static void retry(void)
{
    footer(page.declined ? "Back to play" : "Back", page.declined ? page.play : page.back,
           "Check again", again);
}

static const char *source_text(update_result_t result)
{
    switch (result) {
    case SOURCE_IDLE: return "Waiting";
    case SOURCE_CHECKING: return "Checking...";
    case SOURCE_OFFLINE: return "Offline";
    case SOURCE_NO_GROUP: return "No paired group";
    case SOURCE_NO_PEERS: return "No nearby replies";
    case SOURCE_EMPTY: return "No published release";
    case SOURCE_CURRENT: return "No newer release";
    case SOURCE_NEWER: return "Newer release";
    case SOURCE_CLOCK: return "Could not confirm the time";
    case SOURCE_NETWORK: return "Connection failed";
    case SOURCE_PROTOCOL: return "Invalid response";
    case SOURCE_REJECTED: return "Release rejected";
    case SOURCE_CONFLICT: return "Conflicting images";
    case SOURCE_BUSY: return "Busy. Try again";
    case SOURCE_INTERRUPTED: return "Interrupted";
    }
    return "Unavailable";
}

static int source(int top, const char *label, update_result_t result, uint32_t version)
{
    char text[48];
    if (result == SOURCE_CONFLICT && version)
        snprintf(text, sizeof(text), "Version %" PRIu32 " conflicts", version);
    else if (result == SOURCE_NEWER && version)
        snprintf(text, sizeof(text), "Version %" PRIu32, version);
    else snprintf(text, sizeof(text), "%s", source_text(result));
    mtg_page_caption(page.screen, top, MTG_NOTE_HEIGHT, MTG_NOTE, label);
    top += MTG_NOTE_HEIGHT;
    mtg_page_caption(page.screen, top, MTG_CAPTION_HEIGHT, MTG_VALUE, text);
    return top + MTG_CAPTION_HEIGHT + MTG_ROW_GAP;
}

static const char *result_title(const update_snapshot_t *v)
{
    if (v->internet == SOURCE_CONFLICT || v->nearby == SOURCE_CONFLICT) return "Conflicting firmware";
    if (v->internet == SOURCE_CURRENT && v->nearby == SOURCE_CURRENT) return "Up to date";
    if (v->internet == SOURCE_CURRENT) return "Current on GitHub";
    if (v->nearby == SOURCE_CURRENT) return "Current nearby";
    bool nearby_unavailable = v->nearby == SOURCE_NO_GROUP || v->nearby == SOURCE_NO_PEERS ||
                              v->nearby == SOURCE_OFFLINE;
    if (nearby_unavailable && v->internet == SOURCE_EMPTY) return "No release found";
    if (nearby_unavailable && v->internet == SOURCE_OFFLINE) return "No source available";
    return "Could not check";
}

static void results(const update_snapshot_t *v)
{
    char offer[48];
    const char *title, *hint = "";
    if (v->state == UPDATE_CHECKING) {
        title = "Checking for updates...";
        hint = "No download without your approval.";
        footer("Back", page.back, NULL, NULL);
    } else if (v->state == UPDATE_OFFER) {
        snprintf(offer, sizeof(offer), "Version %" PRIu32 " available", v->candidate.version);
        title = offer;
        hint = v->source == UPDATE_INTERNET ? "Download from GitHub?" : "Download from the nearby group?";
        footer("Not now", decline, "Download", download);
    } else {
        title = result_title(v);
        if (v->internet == SOURCE_CONFLICT || v->nearby == SOURCE_CONFLICT)
            hint = "Images disagree. Nothing was downloaded.";
        retry();
    }
    mtg_page_caption(page.screen, MTG_STATUS_TOP, MTG_STATUS_HEIGHT, MTG_HEADING, title);
    int top = MTG_STATUS_TOP + MTG_STATUS_HEIGHT + MTG_ROW_GAP;
    top = source(top, "Internet", v->internet, v->internet_version);
    top = source(top, "Nearby group", v->nearby, v->nearby_version);
    if (!page.notice && !v->draining)
        mtg_page_caption(page.screen, top, MTG_NOTE_HEIGHT, MTG_HINT, hint);
}

static void progress(const update_snapshot_t *v)
{
    char text[48];
    if (v->verifying) snprintf(text, sizeof(text), "Verifying Version %" PRIu32, v->candidate.version);
    else snprintf(text, sizeof(text), "Version %" PRIu32 "    %d%%", v->candidate.version, v->progress);
    mtg_label_box_set_text(&page.amount, text);
    lv_bar_set_value(page.bar, v->verifying ? 100 : v->progress, LV_ANIM_OFF);
}

static void downloading(const update_snapshot_t *v)
{
    int top = MTG_STATUS_TOP;
    page.amount = mtg_page_caption(page.screen, top, MTG_STATUS_HEIGHT, MTG_VALUE, "");
    top += MTG_STATUS_HEIGHT;
    page.bar = mtg_progress_bar(page.screen, top);
    progress(v);
    top += lv_obj_get_style_height(page.bar, 0) + MTG_SPACE_SM;
    mtg_page_caption(page.screen, top, MTG_NOTE_HEIGHT, MTG_NOTE,
                     v->source == UPDATE_INTERNET ? "From GitHub" : "From a nearby tracker");
    top += MTG_NOTE_HEIGHT;
    mtg_page_caption(page.screen, top, mtg_action_y(page.screen, 0) - top - MTG_CAPTION_HEIGHT, MTG_CAPTION,
                     v->verifying ? "Checking the download.\nYou can keep playing." :
                     "You can keep playing while\nthe update downloads");
    footer("Back", page.back, "Back to play", page.play);
}

static void draw(update_snapshot_t v)
{
    page.shown = v;
    lv_obj_clean(page.screen);
    mtg_page_heading(page.screen, "Update");
    char text[80];
    snprintf(text, sizeof(text), "Running version %s", *v.running ? v.running : "unavailable");
    mtg_page_caption(page.screen, MTG_PAGE_TITLE_BOTTOM, MTG_CAPTION_HEIGHT, MTG_HINT, text);

    // Local activation always outranks radio availability.
    if (v.state == UPDATE_DEFERRED) {
        snprintf(text, sizeof(text), "Version %" PRIu32 " is saved", v.candidate.version);
        mtg_status_message(page.screen, text, v.radio ? "It will start at the next\npower-on. You can\nkeep playing." :
                               "It will start at the next\npower-on. Wireless\ncan stay off.");
        footer("Back", page.back, "Restart choices", revisit);
    } else if (v.state == UPDATE_READY) {
        mtg_status_message(page.screen, "Firmware ready", "Finish any transfer before\nchoosing when to restart.");
        footer("Back", page.back, NULL, NULL);
    } else if (v.state == UPDATE_DOWNLOADING) {
        downloading(&v);
    } else if (!v.radio) {
        mtg_status_message(page.screen, "Wireless is off.",
                "Internet and nearby checks\nneed the radio. Turn it on\nin Power to check.");
        footer("Back", page.back, "Open Power", page.power);
    } else if (v.state == UPDATE_STARTING || v.state == UPDATE_DISABLED || !v.verified || !*v.running) {
        const char *reason = v.state == UPDATE_STARTING ? "Starting the update service." :
            v.missing_seal ? "This build is unsigned.\nInstall signed firmware\nby USB to enable updates." :
            !*v.running ? "Cannot read the running version." :
            "The update service could\nnot start. Try restarting.";
        mtg_status_message(page.screen, "Updates unavailable", reason);
        footer("Back", page.back, NULL, NULL);
    } else if (v.failed_trial) {
        snprintf(text, sizeof(text), "Version %" PRIu32 " did not install", v.failed_trial);
        mtg_status_message(page.screen, text, "The previous version\nis still running.");
        retry();
    } else if (page.declined) {
        mtg_status_message(page.screen, "No download started.", "Check again whenever\nyou are ready.");
        retry();
    } else if (v.state == UPDATE_EXPIRED) {
        mtg_status_message(page.screen, "Offer expired", "Nothing was downloaded.\nCheck again to review\nthe available version.");
        retry();
    } else if (v.state == UPDATE_FAILED && v.source != UPDATE_NONE) {
        mtg_status_message(page.screen, v.verification_failed ? "Could not verify or save\nthe update" : "Download interrupted",
                "Your current version\nis still running.\nCheck again to retry.");
        retry();
    } else if (v.state == UPDATE_IDLE) {
        mtg_status_message(page.screen, "Ready to check", "Check the internet and\nyour nearby group.");
        retry();
    } else results(&v);
    if (page.notice || v.draining)
        mtg_page_caption(page.screen, mtg_action_y(page.screen, 0) - MTG_CAPTION_HEIGHT,
                         MTG_NOTE_HEIGHT, MTG_HINT, v.draining ? "Finishing the previous request..." : page.notice);
    lv_obj_update_layout(page.screen);
}

void update_page_draw(lv_obj_t *screen, lv_event_cb_t back, lv_event_cb_t play, lv_event_cb_t power)
{
    page.screen = screen;
    page.back = back;
    page.play = play;
    page.power = power;
    draw(device_update_snapshot());
}

void update_page_refresh(void)
{
    if (mtg_input_pressed()) return;
    update_snapshot_t v = device_update_snapshot();
    const update_snapshot_t *old = &page.shown;
    // Compare meaningful fields, not padding or unrelated worker activity.
    if (v.state != old->state || v.radio != old->radio || v.verified != old->verified ||
        v.missing_seal != old->missing_seal || v.draining != old->draining ||
        v.verifying != old->verifying || v.verification_failed != old->verification_failed ||
        v.failed_trial != old->failed_trial || strcmp(v.running, old->running) ||
        v.internet != old->internet || v.nearby != old->nearby || v.source != old->source ||
        v.internet_version != old->internet_version || v.nearby_version != old->nearby_version ||
        v.candidate.ticket != old->candidate.ticket || v.candidate.version != old->candidate.version ||
        memcmp(v.candidate.digest, old->candidate.digest, sizeof v.candidate.digest)) {
        page.notice = NULL;
        draw(v);
    } else if (v.state == UPDATE_DOWNLOADING && v.progress != old->progress) {
        // Do not rebuild action buttons for every percentage point.
        page.shown.progress = v.progress;
        progress(&v);
    }
}
