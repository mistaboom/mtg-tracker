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
    result.incoming = !d->origin;
    result.state = !g->saved.radio_pending ? GROUP_SHUTDOWN_DONE :
                   d->partial ? GROUP_SHUTDOWN_PARTIAL :
                   result.incoming ? GROUP_SHUTDOWN_RECEIVING : GROUP_SHUTDOWN_SENDING;
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        result.known += d->known[i] || g->shutdown.observed[i];
        result.confirmed += (d->confirmed >> i) & 1;
        result.busy += (g->shutdown.busy >> i) & 1;
    }
    result.known += d->overflow || g->shutdown.overflow;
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
    // Different retry periods avoid seven receivers repeatedly colliding.
    uint32_t interval = RETRY_MS + (uint32_t)(g->device * 103u % 181u);
    if (!release && (!g->shutdown.sent || now - g->shutdown.last_tx >= interval)) {
        g->shutdown.sent = true;
        g->shutdown.last_tx = now;
        if (s.incoming) {
            if (d->armed) group_shutdown_send(g, busy ? SHUTDOWN_BUSY : SHUTDOWN_SAVED);
        } else {
            // An empty roster permits a local stop only after a real search.
            // Count consecutive queued offers over time, never as peer saves.
            bool queued = group_shutdown_send(g, SHUTDOWN_OFFER);
            if (!queued || s.known || g->storage_error) {
                g->shutdown.offers = 0;
            } else {
                if (!g->shutdown.offers) g->shutdown.first_offer = now;
                if (g->shutdown.offers < 3) ++g->shutdown.offers;
                release = elapsed < WINDOW_MS && g->shutdown.offers >= 3 &&
                          now - g->shutdown.first_offer >= DISCOVER_MS;
            }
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
