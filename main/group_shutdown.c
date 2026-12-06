#include "group_shutdown_internal.h"
#include <string.h>

// A tagged offer repeats the entire batch. A receiver merges and arms it
// atomically, waits for safe work boundaries, then repeats its saved ACK.
// Only a tagged receipt naming that receiver permits automatic release.
// A lost final packet can leave a radio on. No message asserts physical Off.
enum { RETRY_MS = 480, WINDOW_MS = 12000, DISCOVER_MS = 3200, RECEIPTS_MS = 2000 };

static unsigned index_of(const group_delivery_t *d, uint64_t source)
{
    unsigned i = 0;
    while (i < GROUP_PEERS && d->known[i] != source) ++i;
    return i;
}

// Stagger replies from up to seven receivers on the same channel.
static uint32_t retry_interval(const tracker_group_t *g)
{
    return RETRY_MS + (uint32_t)(g->device * 103u % 181u);
}

// An empty roster permits a local stop only after a real search. Count
// consecutive queued offers over time, never as peer confirmations.
static bool searched(bool eligible, uint32_t now, uint8_t *offers, uint32_t *first)
{
    if (!eligible) {
        *offers = 0;
        return false;
    }
    if (!*offers) *first = now;
    if (*offers < 3) ++*offers;
    return *offers >= 3 && now - *first >= DISCOVER_MS;
}

static group_shutdown_status_t counts(const group_delivery_t *d, uint8_t busy)
{
    group_shutdown_status_t s = {.known = d->overflow};
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        s.known += d->known[i] != 0;
        s.confirmed += (d->confirmed >> i) & 1;
        s.busy += (busy >> i) & 1;
    }
    return s;
}

// Remember a newly heard member even if the first roster write fails.
// During sender delivery the slots never move. Carry observations into
// the next roster or decision write, without counting any uncommitted ACK.
static void include_observed(const tracker_group_t *g, group_delivery_t *d)
{
    for (unsigned i = 0; i < GROUP_PEERS; ++i)
        if (g->shutdown.observed[i]) d->known[i] = g->shutdown.observed[i];
    d->overflow |= g->shutdown.overflow;
}

// Only authenticated settings traffic can add a seat. Keep absent members
// in the denominator. The live roster expires too soon and includes public
// application traffic. Outside a delivery, recycle a departed seat if full.
bool group_remember_peer(tracker_group_t *g, group_saved_t *next, uint64_t source)
{
    group_delivery_t *d = &next->delivery;
    if (!g->auth_tag || index_of(d, source) < GROUP_PEERS) return false;
    bool sending = next->radio_pending && d->origin;
    if (sending) {
        include_observed(g, d);
        if (index_of(d, source) < GROUP_PEERS) return true; // Retry a failed write.
    }
    unsigned i = index_of(d, 0);
    if (i == GROUP_PEERS && !next->radio_pending) {
        for (i = 0; i < GROUP_PEERS; ++i) {
            unsigned j = 0;
            while (j < GROUP_PEERS && g->peers[j].id != d->known[i]) ++j;
            if (j == GROUP_PEERS) break;
        }
    }
    if (i == GROUP_PEERS) {
        if (!next->radio_pending || d->overflow) return false;
        if (sending) g->shutdown.overflow = true;
        d->overflow = true; // Never declare full delivery after losing track of a seat.
    } else {
        if (sending) g->shutdown.observed[i] = source;
        d->known[i] = source;
        d->confirmed &= ~(1u << i);
    }
    return true;
}

group_shutdown_status_t group_shutdown_status(const tracker_group_t *g)
{
    group_shutdown_status_t result = {0};
    const group_pref_t *v = group_revision(g, PREF_RADIO);
    const group_delivery_t *d = &g->saved.delivery;
    if (g->saved.radio_local_off || v->value) return result;
    if (!g->saved.id) {
        if (g->saved.radio_pending && (d->partial || v->writer != g->device)) {
            result.incoming = v->writer != g->device;
            result.state = d->finish ? GROUP_SHUTDOWN_RECEIVING : GROUP_SHUTDOWN_PARTIAL;
        }
        return result;
    }
    group_delivery_t observed = *d;
    include_observed(g, &observed);
    result = counts(&observed, g->shutdown.busy);
    result.incoming = !d->origin;
    result.state = !g->saved.radio_pending ? GROUP_SHUTDOWN_DONE :
                   d->partial ? GROUP_SHUTDOWN_PARTIAL :
                   result.incoming ? GROUP_SHUTDOWN_RECEIVING : GROUP_SHUTDOWN_SENDING;
    return result;
}

// Changes to the retry window and explicit local decisions are durable.
// They never go through the edit path or advance a preference clock.
static bool decide(tracker_group_t *g, bool partial, bool finish)
{
    group_saved_t next = g->saved;
    include_observed(g, &next.delivery);
    next.delivery.deferred = false;
    next.delivery.partial = partial;
    next.delivery.finish = finish;
    if (!group_commit(g, &next)) return false;
    memset(&g->shutdown, 0, sizeof(g->shutdown));
    return true;
}

bool group_shutdown_retry(tracker_group_t *g)
{
    return g->saved.id && group_shutdown_status(g).state == GROUP_SHUTDOWN_PARTIAL &&
           decide(g, false, false);
}

bool group_shutdown_finish(tracker_group_t *g)
{
    group_shutdown_state_t state = group_shutdown_status(g).state;
    return (state == GROUP_SHUTDOWN_PARTIAL ||
            (state == GROUP_SHUTDOWN_SENDING && !g->saved.delivery.finish)) && decide(g, false, true);
}

bool group_shutdown_later(tracker_group_t *g)
{
    if (group_shutdown_status(g).state != GROUP_SHUTDOWN_PARTIAL) return false;
    if (g->saved.delivery.deferred) return true;
    group_saved_t next = g->saved;
    include_observed(g, &next.delivery);
    next.delivery.partial = true;
    next.delivery.deferred = true;
    return group_commit(g, &next);
}

// Codec has checked the source tag, current table, complete Off identity,
// frame size and (for a receipt) inclusion of this local address.
void group_shutdown_reply(tracker_group_t *g, uint64_t source, uint8_t kind)
{
    group_shutdown_status_t s = group_shutdown_status(g);
    if (!g->saved.radio_pending || s.state == GROUP_SHUTDOWN_IDLE) return;
    if (s.incoming) {
        if (kind == SHUTDOWN_RECEIPT && source == group_revision(g, PREF_RADIO)->writer &&
            g->saved.delivery.armed && !g->saved.delivery.finish && !g->saved.delivery.deferred)
            decide(g, false, true);
        return;
    }
    if (kind != SHUTDOWN_SAVED && kind != SHUTDOWN_BUSY) return;
    group_saved_t next = g->saved;
    bool changed = group_remember_peer(g, &next, source);
    unsigned i = index_of(&next.delivery, source);
    uint8_t bit = i < GROUP_PEERS ? 1u << i : 0;
    if (kind == SHUTDOWN_SAVED && bit && !(next.delivery.confirmed & bit)) {
        next.delivery.confirmed |= bit;
        changed = true;
    }
    if (changed && !group_commit(g, &next)) return;
    if (changed) g->shutdown.all = false; // Repeat the full receipt window for a late seat.
    uint8_t before = g->shutdown.busy;
    if (kind == SHUTDOWN_BUSY && !(next.delivery.confirmed & bit)) g->shutdown.busy |= bit;
    else g->shutdown.busy &= ~bit;
    if (before != g->shutdown.busy) ++g->generation;
    // Late ACKs still deserve a receipt. A partial sender stays on until
    // the owner explicitly retries or finishes here.
    if (kind == SHUTDOWN_SAVED && bit && s.state == GROUP_SHUTDOWN_PARTIAL)
        group_shutdown_send(g, SHUTDOWN_RECEIPT);
}

void group_shutdown_tick(tracker_group_t *g, uint32_t now, bool busy)
{
    if (!g->saved.radio_pending || g->saved.radio_local_off) return;
    if (g->shutdown.retry_save && (int32_t)(now - g->shutdown.retry_at) < 0) return;
    const group_pref_t *v = group_revision(g, PREF_RADIO);
    const group_delivery_t *d = &g->saved.delivery;
    group_shutdown_status_t s = group_shutdown_status(g);
    if (s.state == GROUP_SHUTDOWN_PARTIAL) return;
    bool release = d->finish || (!g->saved.id && v->writer == g->device);
    if (!g->saved.id && !release) return; // Forget cannot authorize a received Off.
    if (!g->shutdown.active) {
        g->shutdown.active = true;
        g->shutdown.started = now;
    }
    if (busy && !s.incoming) {
        // Do not run down the delivery window while the sender is occupied.
        g->shutdown.started = now;
        g->shutdown.all = false;
        g->shutdown.offers = 0;
        return;
    }
    uint32_t elapsed = now - g->shutdown.started;
    bool all = !s.incoming && s.known && s.known == s.confirmed;
    if (all && !g->shutdown.all) {
        g->shutdown.all_since = now;
        g->shutdown.receipts = 0;
    }
    g->shutdown.all = all;
    uint32_t interval = retry_interval(g);
    if (!release && (!g->shutdown.sent || now - g->shutdown.last_tx >= interval)) {
        g->shutdown.sent = true;
        g->shutdown.last_tx = now;
        if (s.incoming) {
            if (d->armed) group_shutdown_send(g, busy ? SHUTDOWN_BUSY : SHUTDOWN_SAVED);
        } else {
            bool queued = group_shutdown_send(g, SHUTDOWN_OFFER);
            release = searched(queued && !s.known && !g->storage_error, now,
                               &g->shutdown.offers, &g->shutdown.first_offer) && elapsed < WINDOW_MS;
            if (d->confirmed && group_shutdown_send(g, SHUTDOWN_RECEIPT) &&
                all && g->shutdown.receipts < 3) ++g->shutdown.receipts;
        }
    }
    // Each confirmation came from a verified peer. Queuing our own final
    // receipts only provides a drain interval, never evidence of remote Off.
    release |= all && elapsed >= DISCOVER_MS && now - g->shutdown.all_since >= RECEIPTS_MS &&
               g->shutdown.receipts >= 3;
    bool ok = true;
    if (release) {
        if (!busy) ok = group_release_radio(g, v);
    } else if (elapsed >= WINDOW_MS && (!all || now - g->shutdown.all_since >= RECEIPTS_MS)) {
        // Keep the last busy count for the incomplete-delivery explanation.
        uint8_t held = g->shutdown.busy;
        ok = decide(g, true, false);
        g->shutdown.busy = held;
    }
    g->shutdown.retry_save = !ok;
    if (!ok) g->shutdown.retry_at = now + 1000;
}

// Power-off has no saved revision. Reuse radio delivery's authenticated
// seats, timing and progress, but require a live round trip. An offer alone
// can only solicit a fresh challenge. Only its origin can grant that exact
// challenge, and only within this attempt. Never write a shutdown to flash.
// Leave the receiver its ACK burst and a further second to report a
// rejected or ineffective shutdown while the sender is still listening.
enum { GRANT_MS = 2500, ACK_BURST_MS = 1600, POWER_DRAIN_MS = 3000,
       CUT_DEADLINE_MS = POWER_DRAIN_MS - 1000 };

bool group_power_off_available(const tracker_group_t *g)
{
    return g->device && g->saved.id && g->auth_tag && !g->discovering &&
           group_radio_enabled(g) && !g->saved.radio_pending;
}

group_shutdown_status_t group_power_off_status(const tracker_group_t *g)
{
    const group_power_off_t *d = &g->power_off;
    group_shutdown_status_t s = counts(&d->seats, d->busy);
    s.state = d->state;
    s.incoming = d->origin != 0;
    return s;
}

void group_power_off_cancel(tracker_group_t *g)
{
    group_power_off_t *d = &g->power_off;
    if (d->state == GROUP_SHUTDOWN_IDLE) return;
    // Best effort. A member that already accepted may be off by now.
    if (!d->origin && d->state != GROUP_SHUTDOWN_DONE) group_power_send(g, POWER_CANCEL);
    *d = (group_power_off_t){0};
}

void group_power_off_failed(tracker_group_t *g)
{
    const group_power_off_t *d = &g->power_off;
    if (d->origin && d->state == GROUP_SHUTDOWN_DONE && d->seats.confirmed)
        group_power_send(g, POWER_BUSY);
    group_power_off_cancel(g);
}

bool group_power_off_start(tracker_group_t *g, uint64_t nonce, uint32_t now)
{
    if (!group_power_off_available(g) || !nonce) return false;
    group_power_off_t *d = &g->power_off;
    // A replayed invitation can solicit a challenge but cannot lock the UI.
    if (d->state != GROUP_SHUTDOWN_IDLE &&
        !(d->state == GROUP_SHUTDOWN_RECEIVING && !d->seats.confirmed)) return false;
    *d = (group_power_off_t){.state = GROUP_SHUTDOWN_SENDING, .request = nonce, .started = now, .serviced = now};
    memcpy(d->seats.known, g->saved.delivery.known, sizeof(d->seats.known));
    return true;
}

bool group_power_off_retry(tracker_group_t *g, uint32_t now)
{
    group_power_off_t *d = &g->power_off;
    if (d->state != GROUP_SHUTDOWN_PARTIAL || !group_power_off_available(g)) return false;
    // Keep already accepted seats. Obtain a new operation nonce on the next
    // tick, so no delayed response from the old attempt can authorize this one.
    *d = (group_power_off_t){.state = GROUP_SHUTDOWN_SENDING, .seats = d->seats, .started = now, .serviced = now};
    return true;
}

bool group_power_off_finish(tracker_group_t *g)
{
    if (g->power_off.state != GROUP_SHUTDOWN_PARTIAL) return false;
    g->power_off.state = GROUP_SHUTDOWN_DONE;
    return true;
}

static unsigned power_seat(group_power_off_t *d, uint64_t source)
{
    unsigned i = index_of(&d->seats, source);
    if (i == GROUP_PEERS) {
        i = index_of(&d->seats, 0);
        if (i == GROUP_PEERS) d->seats.overflow = true;
        else d->seats.known[i] = source;
    }
    return i;
}

void group_power_receive(tracker_group_t *g, uint64_t source, uint8_t kind,
                         uint64_t request, uint64_t challenge, bool named)
{
    group_power_off_t *d = &g->power_off;
    if (kind == POWER_OFFER && !named && d->state == GROUP_SHUTDOWN_IDLE) {
        *d = (group_power_off_t){.state = GROUP_SHUTDOWN_RECEIVING, .origin = source,
                                  .request = request, .started = g->now,
                                  .serviced = g->now, .last_offer = g->now};
        d->seats.known[0] = source;
        return;
    }
    if (!d->request || request != d->request) return;
    if (d->state == GROUP_SHUTDOWN_RECEIVING && source == d->origin) {
        if (kind == POWER_OFFER) d->last_offer = g->now;
        if (kind == POWER_CANCEL && !d->seats.confirmed) group_power_off_cancel(g);
        else if (kind == POWER_OFFER && named && challenge && challenge == d->challenge[0] && !d->draining) {
            d->start_drain = true;
            d->sent = false;
        }
        return;
    }
    if (d->state != GROUP_SHUTDOWN_SENDING ||
        (kind != POWER_READY && kind != POWER_BUSY && kind != POWER_ACCEPT)) return;
    unsigned i = power_seat(d, source);
    if (i == GROUP_PEERS) return;
    uint8_t bit = 1u << i;
    if (kind == POWER_BUSY) {
        if ((!d->challenge[i] && !(d->seats.confirmed & bit)) ||
            (challenge && challenge == d->challenge[i])) {
            d->busy |= bit;
            d->seats.confirmed &= ~bit;
        }
    } else if (kind == POWER_READY && !d->challenge[i] && !(d->seats.confirmed & bit)) {
        // Pin one challenge per member per attempt. A freshly rebooted
        // tracker cannot be shut down twice by a still-retrying sender.
        d->challenge[i] = challenge;
        d->busy &= ~bit;
    } else if (kind == POWER_ACCEPT && d->challenge[i] == challenge &&
               !(d->busy & bit) && !(d->seats.confirmed & bit)) {
        d->seats.confirmed |= bit;
        d->busy &= ~bit;
        d->start_drain = true;
    }
}

static bool transmit_due(tracker_group_t *g, uint32_t now)
{
    group_power_off_t *d = &g->power_off;
    if (d->sent && now - d->last_tx < retry_interval(g)) return false;
    d->sent = true;
    d->last_tx = now;
    return true;
}

static void receive_power_tick(tracker_group_t *g, uint32_t now, bool busy, uint64_t (*nonce)(void))
{
    group_power_off_t *d = &g->power_off;
    // Even a correctly signed grant goes stale quickly. Replayed offers
    // cannot renew this deadline. A retry must issue a new challenge.
    if (!d->seats.confirmed && (now - d->started >= WINDOW_MS || now - d->last_offer >= GRANT_MS ||
        (d->challenge[0] && now - d->challenged_at >= GRANT_MS))) {
        group_power_off_cancel(g);
        return;
    }
    if ((busy && d->challenge[0]) ||
        (d->draining && now - d->drain_since >= CUT_DEADLINE_MS)) {
        // Several short stalls can also consume the time reserved for
        // reporting a failed cut. Decline instead of acting on a late grant.
        group_power_send(g, POWER_BUSY);
        group_power_off_cancel(g);
        return;
    }
    if (d->draining && now - d->drain_since >= ACK_BURST_MS) {
        // Give at least three opportunities to transmit an ACK before the
        // supply is cut. The sender waits a longer interval after hearing one.
        if (d->seats.confirmed) d->state = GROUP_SHUTDOWN_DONE;
        else group_power_off_cancel(g);
        return;
    }
    if (!transmit_due(g, now)) return;
    if (!busy && !d->challenge[0] && nonce) {
        d->challenge[0] = nonce();
        d->challenged_at = now;
    }
    if (!d->challenge[0]) group_power_send(g, POWER_BUSY);
    else if (!d->draining) group_power_send(g, POWER_READY);
    else if (group_power_send(g, POWER_ACCEPT)) d->seats.confirmed = 1;
}

void group_power_off_tick(tracker_group_t *g, uint32_t now, bool busy, uint64_t (*nonce)(void))
{
    group_power_off_t *d = &g->power_off;
    if (!group_power_off_available(g)) {
        group_power_off_cancel(g);
        return;
    }
    if (d->state != GROUP_SHUTDOWN_RECEIVING && d->state != GROUP_SHUTDOWN_SENDING) return;
    // Never convert a stalled service loop into a late automatic power cut.
    // This also bounds the time an unanswered offer can occupy a receiver.
    if (now - d->serviced >= RECEIPTS_MS) {
        if (d->origin) {
            if (d->seats.confirmed) group_power_send(g, POWER_BUSY);
            group_power_off_cancel(g);
        } else {
            d->state = GROUP_SHUTDOWN_PARTIAL;
            group_power_send(g, POWER_CANCEL);
        }
        return;
    }
    d->serviced = now;
    // Receive callbacks can run before this tick refreshes the service
    // clock. Never count that gap toward the receiver burst or sender drain.
    if (d->start_drain) {
        d->start_drain = false;
        d->draining = true;
        d->drain_since = now;
    }
    if (d->state == GROUP_SHUTDOWN_RECEIVING) {
        receive_power_tick(g, now, busy, nonce);
        return;
    }
    // Count authenticated members learned from ordinary snapshots during
    // discovery too, including older firmware that cannot answer an offer.
    for (unsigned i = 0; i < GROUP_PEERS; ++i)
        if (g->saved.delivery.known[i]) power_seat(d, g->saved.delivery.known[i]);
    group_shutdown_status_t s = group_power_off_status(g);
    uint32_t elapsed = now - d->started;
    bool drained = !d->draining || now - d->drain_since >= POWER_DRAIN_MS;
    if (elapsed >= WINDOW_MS) {
        if (!drained) return;
        d->state = !busy && s.known && s.confirmed == s.known ? GROUP_SHUTDOWN_DONE : GROUP_SHUTDOWN_PARTIAL;
        if (d->state == GROUP_SHUTDOWN_PARTIAL) group_power_send(g, POWER_CANCEL);
        return;
    }
    if (busy) return;
    if (!d->request && nonce) d->request = nonce();
    if (transmit_due(g, now)) {
        bool queued = group_power_send(g, POWER_OFFER);
        if (searched(queued && !s.known && !g->storage_error, now, &d->offers, &d->first_offer))
            d->state = GROUP_SHUTDOWN_DONE;
    }
    if (s.known && s.confirmed == s.known && elapsed >= DISCOVER_MS && drained)
        d->state = GROUP_SHUTDOWN_DONE;
}
