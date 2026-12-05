#include "fw_manual.h"
#include "fw_online.h"
#include "board_diagnostics.h"
#include <string.h>

enum { SEARCH_MS = 5000, OFFER_MS = 120000, CHECK_MS = 65000, PULL_MS = 60 * 60 * 1000 };

bool fw_identity_equal(const update_identity_t *a, const update_identity_t *b)
{
    return a && b && a->ticket && a->ticket == b->ticket && a->version == b->version &&
           !memcmp(a->digest, b->digest, sizeof a->digest);
}

void fw_manual_refresh(fw_manual_t *s)
{
    update_snapshot_t *v = &s->view;
    const fw_record_t *r = &s->install->record;
    if (v->state == UPDATE_DOWNLOADING && v->source == UPDATE_NEARBY && !s->peer->downloading) {
        bool staged = s->install->record.phase == FW_READY;
        board_diagnostics_fw(DIAG_SRC_PEER, staged ? DIAG_UPDATE_STAGED : DIAG_UPDATE_CANCELLED);
        if (!staged) {
            v->nearby = SOURCE_INTERRUPTED;
            v->state = UPDATE_FAILED;
        }
    }
    // HTTPS can still have its completion queued after a failed final feed.
    // Report that failure immediately instead of dropping back to 0%.
    if ((v->state == UPDATE_DOWNLOADING || v->state == UPDATE_FAILED) &&
        v->source != UPDATE_NONE && s->install->verification_failed) {
        v->state = UPDATE_FAILED;
        v->verification_failed = true;
        if (v->source == UPDATE_INTERNET) v->internet = SOURCE_REJECTED;
        else v->nearby = SOURCE_REJECTED;
    }
    if (v->verified && (r->phase == FW_READY || r->phase == FW_DEFERRED)) {
        v->state = r->phase == FW_READY ? UPDATE_READY : UPDATE_DEFERRED;
        v->candidate.version = r->candidate;
        memcpy(v->candidate.digest, r->digest, sizeof r->digest);
    }
    v->progress = fw_progress(s->install);
    if (v->state == UPDATE_DOWNLOADING && v->progress < 0) v->progress = 0;
    v->draining = (!s->online || v->verification_failed) && fw_online_busy();
    v->busy = fw_online_busy() || fw_peer_busy(s->peer) || s->install->writing ||
              v->state == UPDATE_DOWNLOADING || v->state == UPDATE_CHECKING;
    v->radio = s->env.radio;
}

void fw_manual_init(fw_manual_t *s, fw_install_t *f, fw_peer_t *p, const char *running)
{
    *s = (fw_manual_t){.install = f, .peer = p};
    s->view.verified = f->healthy;
    s->view.failed_trial = f->healthy ? f->failed_trial : 0;
    s->view.state = f->healthy ? UPDATE_IDLE : UPDATE_DISABLED;
    if (running) {
        size_t n = 0;
        while (n + 1 < sizeof s->view.running && running[n]) ++n;
        memcpy(s->view.running, running, n);
    }
    fw_manual_refresh(s);
}

static update_result_t result(fw_result_t r)
{
    switch (r) {
    case HTTP_EMPTY: return SOURCE_EMPTY;
    case HTTP_CURRENT: return SOURCE_CURRENT;
    case HTTP_CLOCK: return SOURCE_CLOCK;
    case HTTP_NETWORK: return SOURCE_NETWORK;
    case HTTP_REJECTED: return SOURCE_REJECTED;
    case HTTP_BUSY: return SOURCE_BUSY;
    case HTTP_CANCELLED: return SOURCE_INTERRUPTED;
    default: return SOURCE_PROTOCOL;
    }
}

// Only the highest eligible version can become an offer. Compare the complete
// signed body, since two valid signatures over one image need not be equal.
// Internet wins identical ties, then the lowest peer ID. Arrival order is irrelevant.
static update_result_t consider(fw_manual_t *s, uint64_t from, const fw_manifest_t *m)
{
    fw_install_t *f = s->install;
    uint32_t version = fw_version(m), running = fw_version(&f->running);
    if (version <= running) {
        if (!fw_authentic(m, f->io.capacity)) return SOURCE_REJECTED;
        if (version == running && !fw_same_image(m, &f->running)) return SOURCE_CONFLICT;
        return SOURCE_CURRENT;
    }
    if (!fw_eligible(f, m)) return SOURCE_REJECTED;
    uint32_t *highest = from ? &s->view.nearby_version : &s->view.internet_version;
    if (version > *highest) *highest = version;
    uint32_t best = fw_version(&s->best);
    if (version > best) s->conflict = false;
    if (version == best && !fw_same_image(&s->best, m)) s->conflict = true;
    if (version > best || (version == best && from < s->from)) {
        s->best = *m;
        s->from = from;
    }
    return SOURCE_NEWER;
}

static void found(void *ctx, uint64_t from, const fw_manifest_t *m)
{
    fw_manual_t *s = ctx;
    if (!from || !s->searching || s->view.state != UPDATE_CHECKING) return;
    update_result_t r = consider(s, from, m);
    // One valid newer reply suffices even if another member is older or invalid.
    update_result_t prior = s->view.nearby;
    if (prior == SOURCE_NEWER) return;
    if (r == SOURCE_NEWER || r == SOURCE_CONFLICT || prior == SOURCE_CHECKING ||
        (r == SOURCE_REJECTED && prior == SOURCE_CURRENT)) s->view.nearby = r;
}

static void stop_search(fw_manual_t *s, update_result_t unanswered)
{
    if (!s->searching) return;
    fw_peer_stop(s->peer);
    s->searching = false;
    if (s->view.nearby == SOURCE_CHECKING) s->view.nearby = unanswered;
}

static void finish_check(fw_manual_t *s)
{
    update_snapshot_t *v = &s->view;
    if (v->state != UPDATE_CHECKING || s->online || s->searching || fw_online_busy()) return;
    uint32_t version = fw_version(&s->best);
    if (s->conflict) {
        if (v->nearby_version == version) v->nearby = SOURCE_CONFLICT;
        if (v->internet_version == version) v->internet = SOURCE_CONFLICT;
        v->state = UPDATE_FAILED;
    } else if (version) {
        v->state = UPDATE_OFFER;
        v->source = s->from ? UPDATE_NEARBY : UPDATE_INTERNET;
        v->candidate.version = version;
        memcpy(v->candidate.digest, s->best.bytes + 48, sizeof v->candidate.digest);
        s->offered = s->env.now;
    } else v->state = UPDATE_RESULT;
}

static void clear(fw_manual_t *s, update_state_t state)
{
    stop_search(s, SOURCE_INTERRUPTED);
    s->online = s->conflict = false;
    s->best = (fw_manifest_t){0};
    s->from = s->nonce = 0;
    s->view.candidate = (update_identity_t){0};
    s->view.internet_version = s->view.nearby_version = 0;
    s->view.source = UPDATE_NONE;
    s->view.failed_trial = 0;
    s->view.verification_failed = false;
    s->view.internet = s->view.nearby = SOURCE_IDLE;
    s->view.state = state;
}

bool fw_manual_check(fw_manual_t *s, uint64_t ticket, uint64_t nonce)
{
    update_snapshot_t *v = &s->view;
    if (!ticket || !v->verified || s->install->record.phase != FW_IDLE ||
        s->install->writing || s->install->restarting || fw_online_busy() ||
        v->state == UPDATE_CHECKING || v->state == UPDATE_DOWNLOADING ||
        (v->state == UPDATE_OFFER && ticket == v->candidate.ticket)) return false;
    clear(s, UPDATE_CHECKING);
    v->candidate.ticket = ticket;
    s->started = s->env.now;
    s->nonce = nonce;
    v->internet = v->nearby = s->env.handoff ? SOURCE_BUSY : SOURCE_OFFLINE;
    if (s->env.radio && !s->env.handoff) {
        if (s->env.permit) {
            s->online = fw_online_start(s->env.permit, NULL);
            v->internet = s->online ? SOURCE_CHECKING : SOURCE_NETWORK;
        }
        if (!s->env.grouped) v->nearby = SOURCE_NO_GROUP;
        else if (!nonce) v->nearby = SOURCE_INTERRUPTED;
        else {
            s->searching = true;
            v->nearby = SOURCE_CHECKING;
            fw_peer_check(s->peer, nonce, found, s);
            board_diagnostics_fw(DIAG_SRC_PEER, DIAG_UPDATE_CHECK);
        }
    }
    finish_check(s);
    fw_manual_refresh(s);
    return true;
}

void fw_manual_leave(fw_manual_t *s, uint64_t ticket)
{
    if (!ticket || ticket != s->view.candidate.ticket) return;
    if (s->view.state == UPDATE_CHECKING || s->view.state == UPDATE_OFFER) {
        // Late network deliveries are drained with a revoked permit.
        clear(s, UPDATE_IDLE);
        fw_manual_refresh(s);
    }
}

bool fw_manual_download(fw_manual_t *s, const update_identity_t *shown)
{
    update_snapshot_t *v = &s->view;
    if (v->state != UPDATE_OFFER || !fw_identity_equal(shown, &v->candidate) ||
        s->env.now - s->offered >= OFFER_MS) return false;
    s->install->verification_failed = false;
    bool allowed = s->env.radio && !s->env.handoff && !fw_online_busy();
    bool ok;
    if (v->source == UPDATE_INTERNET) {
        ok = allowed && s->env.permit && fw_online_start(s->env.permit, &s->best);
        s->online = ok;
        if (!ok) v->internet = SOURCE_INTERRUPTED;
    } else {
        ok = allowed && s->env.grouped &&
             fw_peer_download(s->peer, s->from, s->nonce, &s->best);
        if (!ok) v->nearby = SOURCE_INTERRUPTED;
        else board_diagnostics_fw(DIAG_SRC_PEER, DIAG_UPDATE_START);
    }
    s->started = s->env.now;
    v->state = ok ? UPDATE_DOWNLOADING : UPDATE_FAILED;
    fw_manual_refresh(s);
    return ok;
}

static void internet(fw_manual_t *s)
{
    fw_result_t r;
    fw_manifest_t m;
    unsigned permit = s->online && s->env.radio && !s->env.handoff ? s->env.permit : 0;
    if (!fw_online_tick(s->install, permit, s->env.playing, &r, &m) || !s->online) return;
    s->online = false;
    update_snapshot_t *v = &s->view;
    if (v->state == UPDATE_CHECKING && r == HTTP_FOUND && permit) {
        v->internet = consider(s, 0, &m);
        if (v->internet != SOURCE_NEWER)
            board_diagnostics_fw(DIAG_SRC_HTTPS, v->internet == SOURCE_CURRENT ?
                                 DIAG_UPDATE_CURRENT : DIAG_UPDATE_REJECTED);
    } else if (r != HTTP_STAGED) {
        v->internet = result(permit ? r : HTTP_CANCELLED);
        if (v->state == UPDATE_DOWNLOADING) v->state = UPDATE_FAILED;
    }
}

void fw_manual_tick(fw_manual_t *s, fw_environment_t e)
{
    update_snapshot_t *v = &s->view;
    bool was_radio = s->env.radio;
    bool changed = e.membership != s->env.membership || e.grouped != s->env.grouped;
    s->env = e;
    if (!v->verified) { fw_manual_refresh(s); return; }
    bool pulling = v->state == UPDATE_DOWNLOADING && v->source == UPDATE_NEARBY;
    if (changed || (!e.radio && was_radio)) {
        fw_peer_reset(s->peer);
        if ((v->state == UPDATE_CHECKING && (s->searching || s->from)) ||
            (v->state == UPDATE_OFFER && (s->from || !e.radio))) {
            clear(s, UPDATE_FAILED);
            v->nearby = SOURCE_INTERRUPTED;
        }
    }
    if (v->state == UPDATE_OFFER && e.now - s->offered >= OFFER_MS)
        clear(s, UPDATE_EXPIRED);
    if (s->searching && e.now - s->started >= SEARCH_MS) {
        // Rejected queue attempts consume retries but cannot yield a reply.
        stop_search(s, s->peer->query_queued ? SOURCE_NO_PEERS : SOURCE_BUSY);
    }
    if (s->online && v->state == UPDATE_CHECKING && e.now - s->started >= CHECK_MS) {
        s->online = false;
        v->internet = SOURCE_INTERRUPTED;
    }
    internet(s);
    if (pulling && e.now - s->started >= PULL_MS) fw_peer_stop(s->peer);
    if (e.radio && e.grouped && !e.handoff && !e.playing) fw_peer_tick(s->peer, e.now);
    finish_check(s);
    fw_manual_refresh(s);
}
