#include "radio_plan.h"
#include <string.h>

enum {
    HOP_MS = 180, PROBE_MS = 80, HINT_MS = 8000,
    // Stay through several normal broadcasts after finding our table. A
    // returning tracker can learn the replacement profile before trying
    // its old one, even if the old AP still accepts it.
    CATCH_UP_MS = 8000
};

static radio_hint_t *hint(radio_plan_t *p, uint64_t id, uint32_t now)
{
    radio_hint_t *oldest = p->hints;
    for (unsigned i = 0; i < GROUP_NEARBY; ++i) {
        radio_hint_t *h = &p->hints[i];
        if (h->id == id) return h;
        if (!h->id || (oldest->id && now - h->seen > now - oldest->seen)) oldest = h;
    }
    return oldest;
}

void radio_plan_hear(radio_plan_t *p, tracker_group_t *g, uint32_t now,
                     uint8_t channel, const uint8_t *bytes, size_t len)
{
    if (len == 3 && !memcmp(bytes, "MP\1", 3)) {
        if (g->saved.id && (!p->answered || now - p->last_answer >= 100)) {
            g->due = g->private_due = true;
            p->answered = true;
            p->last_answer = now;
        }
        return;
    }
    if (!channel || len < GROUP_WIRE_HEADER + GROUP_NAME_MAX + 1 ||
        memcmp(bytes, "MG", 2) || bytes[2] != GROUP_SETTINGS_VERSION || bytes[3] != 1) return;
    uint64_t id = 0;
    for (unsigned i = 0; i < 8; ++i) id |= (uint64_t)bytes[4+i] << (8*i);
    if (!id) return;
    *hint(p, id, now) = (radio_hint_t){id, now, channel};
    if (id == p->member && p->sweep == channel && channel != p->home_at_search) {
        p->hold = p->previous_hold = channel;
        p->hold_started = now;
        p->sweep = 0;
        p->last_search = now;
    }
}

radio_action_t radio_plan_step(radio_plan_t *p, tracker_group_t *g,
                              uint32_t now, uint8_t first, uint8_t last, bool busy)
{
    const uint8_t home = first <= 6 && last >= 6 ? 6 : first;
    const uint64_t member = g->saved.id, target = member ? member : g->saved.joining;
    const radio_hint_t *h = hint(p, target, now);
    bool heard = target && h->id == target && now - h->seen < HINT_MS &&
                 h->channel >= first && h->channel <= last;
    bool joining = g->discovering || g->saved.joining;
    bool changed = member != p->member;
    if (changed) {
        p->member = member;
        p->sweep = p->hold = p->previous_hold = 0;
        p->last_search = now;
    }
    // A pending transfer may have been restored far from its table. Keep
    // the working channel when a partner is live. Continue looking after
    // isolation. A waiting Join sends a probe every second on its channel.
    bool stay = busy && (heard || (p->answered && now - p->last_answer < HINT_MS));
    if (g->private_changed && !stay) {
        g->private_changed = false;
        // The writer has verified its replacement profile. Briefly return
        // to the previous peers to pass it on, even when verifying the new
        // AP took longer than the ordinary channel hint lifetime.
        if (member && h->id == member && now - h->seen < 90000 &&
            h->channel >= first && h->channel <= last && h->channel != p->associated_channel) {
            p->hold = p->previous_hold = h->channel;
            p->hold_started = p->last_search = now;
            p->sweep = 0;
            g->private_due = true;
        }
    }
    if (p->hold && ((!stay && now - p->hold_started >= CATCH_UP_MS) ||
                    p->hold < first || p->hold > last)) p->hold = 0;

    // Two live parts of a table can each hear old peers on their own
    // channel. Search periodically even then. Start after the last match
    // so a stale nearby member cannot hide another channel indefinitely.
    // Stagger by device, and defer optional movement during a handoff.
    uint32_t interval = (heard ? 240000u : p->associated ? 120000u : 16000u) +
                        (uint32_t)(g->device * 1543u % (heard ? 41003u : 7001u));
    bool search = joining && !heard;
    if (member && !stay && !p->hold &&
        ((changed && !heard && !p->associated) || now - p->last_search >= interval)) search = true;
    if ((joining && heard) || (!joining && !member) || stay) p->sweep = 0;
    bool hop = false;
    if (p->sweep && (p->sweep < first || p->sweep > last || now - p->last_hop >= HOP_MS)) {
        p->sweep = p->sweep < first || p->sweep >= last ? first : p->sweep + 1;
        if (p->sweep == p->start || p->start < first || p->start > last) {
            p->sweep = 0;
            p->last_search = now;
            search = joining;
        }
        hop = true;
    }
    if (!p->sweep && search) {
        // A healthy home channel needs no extra catch-up dwell when the
        // search wraps. Reconnect as soon as the other channels are checked.
        p->home_at_search = heard ? p->associated_channel : 0;
        uint8_t previous = p->previous_hold ? p->previous_hold : heard ? h->channel : 0;
        p->start = p->sweep = !joining && previous >= first && previous < last ?
                              previous + 1 : first;
        hop = true;
    }
    if (hop) p->last_hop = now;
    bool probing = p->sweep || joining;
    bool probe = probing && (hop || !p->probing ||
                             now - p->last_probe >= (p->sweep ? PROBE_MS : 1000u));
    p->probing = probing;
    if (probe) p->last_probe = now;
    return (radio_action_t){
        .channel = p->sweep ? p->sweep : p->hold ? p->hold : heard ? h->channel : home,
        .probe = probe,
        .defer_station = stay,
        .pause_station = joining || p->sweep || p->hold
    };
}
