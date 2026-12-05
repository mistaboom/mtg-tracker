#include "fw_peer.h"
#include <string.h>

// v2 inside the group envelope, all integers little endian.
// QUERY broadcasts a check nonce. Everything else names one destination
// followed by that nonce. INFO carries a responder challenge and running
// manifest. READ carries offset, echoed challenge and full signed identity.
// DATA carries offset + one block. A captured QUERY can solicit fresh metadata,
// but its old READ cannot authorize a block after expiry, reset or reboot.
// Routing prevents mix-ups, not forgery. Only signed manifests and verified
// flash bytes establish trust. No request can make a receiver start a pull.
enum {
    QUERY = 0x21, INFO, READ, DATA,
    ADDRESS = 17, HEADER = ADDRESS + 4, INFO_BODY = ADDRESS + 8, READ_BODY = HEADER + 8,
    PAYLOAD = GROUP_MESSAGE_MAX - GROUP_TAG_SIZE, BLOCK = PAYLOAD - HEADER,
    GAP = 20, DISCOVERY_RETRY = 900, RETRY = 450, TRIES = 5,
    SESSION = 10 * 60 * 1000, SERVING_GRACE = 5000,
};
_Static_assert(BLOCK > 0 && (int)BLOCK <= (int)FW_CHUNK, "Block fits installer and authenticated frame");
_Static_assert(READ_BODY + FW_SIGNED <= PAYLOAD, "Request fits group payload");
_Static_assert(INFO_BODY + FW_MANIFEST <= PAYLOAD, "Reply fits group payload");

static uint64_t get(const uint8_t *p, unsigned n)
{
    uint64_t x = 0;
    for (unsigned i = 0; i < n; ++i) x |= (uint64_t)p[i] << (8 * i);
    return x;
}

static void put(uint8_t *p, uint64_t x, unsigned n)
{
    for (unsigned i = 0; i < n; ++i) p[i] = x >> (8 * i);
}

static void address(uint8_t *out, uint8_t kind, uint64_t id, uint64_t nonce)
{
    out[0] = kind;
    put(out + 1, id, 8);
    put(out + 9, nonce, 8);
}

static size_t block(const fw_manifest_t *m, uint32_t off)
{
    uint32_t size = fw_length(m);
    if (off >= size || off % BLOCK) return 0;
    return size - off < BLOCK ? size - off : BLOCK;
}

void fw_peer_init(fw_peer_t *p, fw_install_t *i, uint64_t self, fw_peer_send_fn send, void *ctx)
{
    *p = (fw_peer_t){.install = i, .self = self, .send = send, .ctx = ctx};
}

void fw_peer_seed(fw_peer_t *p, uint64_t seed)
{
    if (!p->next_challenge) p->next_challenge = seed;
}

void fw_peer_stop(fw_peer_t *p)
{
    if (p->downloading) fw_cancel(p->install);
    p->downloading = false;
    // Keep the last check's challenges while the user considers its offer.
    p->source = p->challenge = 0;
    p->attempts = 0;
    p->found = NULL;
    p->found_ctx = NULL;
}

void fw_peer_reset(fw_peer_t *p)
{
    uint64_t next = p->next_challenge;
    fw_peer_stop(p);
    fw_peer_init(p, p->install, p->self, p->send, p->ctx);
    p->next_challenge = next;
}

void fw_peer_check(fw_peer_t *p, uint64_t nonce, fw_peer_found_fn found, void *ctx)
{
    if (!nonce || !found || p->downloading || p->found) return;
    memset(p->offers, 0, sizeof p->offers);
    p->nonce = nonce;
    p->found = found;
    p->found_ctx = ctx;
    p->query_queued = false;
    p->attempts = 0;
}

bool fw_peer_download(fw_peer_t *p, uint64_t source, uint64_t nonce, const fw_manifest_t *approved)
{
    if (!nonce || nonce != p->nonce || !source || p->found || p->downloading) return false;
    uint64_t challenge = 0;
    for (unsigned j = 0; j < GROUP_PEERS; ++j)
        if (p->offers[j].id == source) challenge = p->offers[j].challenge;
    if (!challenge || !fw_offer(p->install, approved)) return false;
    memset(p->offers, 0, sizeof p->offers);
    p->challenge = challenge;
    p->source = source;
    p->attempts = 0;
    p->downloading = true;
    return true;
}

bool fw_peer_busy(const fw_peer_t *p)
{
    if (p->found || p->downloading) return true;
    for (unsigned j = 0; j < GROUP_PEERS; ++j) {
        const fw_remote_t *r = &p->remote[j];
        if (r->announce || r->requested || r->serving) return true;
    }
    return false;
}

// One pending reply per requester. Prefer unused slots, then the oldest
// quiet session when the group roster turns over.
static fw_remote_t *remote(fw_peer_t *p, uint64_t id, bool create)
{
    fw_remote_t *oldest = NULL;
    for (unsigned j = 0; j < GROUP_PEERS; ++j) {
        fw_remote_t *r = &p->remote[j];
        if (r->id == id) return r;
        if (!create || r->announce || r->requested || r->serving) continue;
        if (!oldest || !r->id || (oldest->id && p->now - r->seen > p->now - oldest->seen))
            oldest = r;
    }
    return oldest;
}

void fw_peer_receive(fw_peer_t *p, uint64_t from, const uint8_t *b, size_t len)
{
    fw_install_t *i = p->install;
    if (!i->healthy || i->restarting || !from || from == p->self || !b || !len) return;
    if (*b == QUERY && len == 9) {
        uint64_t nonce = get(b + 1, 8);
        fw_remote_t *r = remote(p, from, true);
        if (!nonce || !r || !p->next_challenge) return;
        if (r->id != from || r->nonce != nonce || p->now - r->seen >= SESSION) {
            *r = (fw_remote_t){.id = from, .nonce = nonce, .seen = p->now,
                               .challenge = p->next_challenge++};
            if (!p->next_challenge) ++p->next_challenge;
        }
        r->announce = true;
        return;
    }
    if (len < ADDRESS || get(b + 1, 8) != p->self) return;
    uint64_t nonce = get(b + 9, 8);
    if (*b == INFO && len == INFO_BODY + FW_MANIFEST && p->found && p->query_queued &&
        nonce == p->nonce) {
        uint64_t challenge = get(b + ADDRESS, 8);
        if (!challenge) return;
        for (unsigned j = 0; j < GROUP_PEERS; ++j) {
            if (p->offers[j].id && p->offers[j].id != from) continue;
            p->offers[j].id = from;
            p->offers[j].challenge = challenge;
            fw_manifest_t m;
            memcpy(m.bytes, b + INFO_BODY, FW_MANIFEST);
            p->found(p->found_ctx, from, &m);
            break;
        }
        return;
    }
    if (len < HEADER) return;
    uint32_t off = get(b + ADDRESS, 4);
    if (*b == READ && len == READ_BODY + FW_SIGNED && block(&i->running, off) &&
        !memcmp(b + READ_BODY, i->running.bytes, FW_SIGNED)) {
        fw_remote_t *r = remote(p, from, false);
        if (!r || !r->answered || nonce != r->nonce || get(b + HEADER, 8) != r->challenge ||
            p->now - r->seen >= SESSION) return;
        // Only forward progress renews a lease. Replaying an old QUERY or a
        // duplicate READ cannot keep it alive or rewind an active transfer.
        if (off != r->offset && (!r->begun || off != r->offset + BLOCK)) return;
        if (!r->begun || off != r->offset) r->seen = p->now;
        r->begun = true;
        r->requested = r->serving = true;
        r->offset = off;
    } else if (*b == DATA && p->downloading && from == p->source && nonce == p->nonce &&
               p->attempts && off == i->offset && len > HEADER &&
               len - HEADER == block(&i->incoming, off)) {
        p->attempts = 0;
        if (!fw_feed(i, off, b + HEADER, len - HEADER) || !i->writing) fw_peer_stop(p);
    }
}

static bool reply(fw_peer_t *p, uint8_t *out)
{
    for (unsigned j = 0; j < GROUP_PEERS; ++j) {
        fw_remote_t *r = &p->remote[p->next];
        p->next = (p->next + 1) % GROUP_PEERS;
        if (r->requested) {
            r->requested = false;
            size_t n = block(&p->install->running, r->offset);
            address(out, DATA, r->id, r->nonce);
            put(out + ADDRESS, r->offset, 4);
            if (n && fw_serve(p->install, r->offset, out + HEADER, n))
                p->send(p->ctx, out, HEADER + n);
            return true;
        }
        if (r->announce) {
            r->announce = false;
            address(out, INFO, r->id, r->nonce);
            put(out + ADDRESS, r->challenge, 8);
            memcpy(out + INFO_BODY, p->install->running.bytes, FW_MANIFEST);
            if (p->send(p->ctx, out, INFO_BODY + FW_MANIFEST)) r->answered = true;
            return true;
        }
    }
    return false;
}

void fw_peer_tick(fw_peer_t *p, uint32_t now)
{
    p->now = now;
    if (!p->install->healthy || p->install->restarting) return;
    for (unsigned j = 0; j < GROUP_PEERS; ++j) {
        fw_remote_t *r = &p->remote[j];
        if (!r->id) continue;
        if (now - r->seen >= SERVING_GRACE) r->serving = false;
        if (now - r->seen >= SESSION) *r = (fw_remote_t){0};
    }
    if (p->started && now - p->sent < GAP) return;

    // At most one packet per tick. Alternate inbound and outbound work.
    // Even a local queue rejection consumes a bounded attempt.
    uint8_t out[PAYLOAD];
    bool check = p->found && p->attempts < TRIES &&
                 (!p->attempts || now - p->requested >= DISCOVERY_RETRY);
    bool pull = p->downloading &&
                (!p->attempts || now - p->requested >= RETRY + p->self * 37 % 127);
    if (((!check && !pull) || !p->pull_turn) && reply(p, out)) {
        p->pull_turn = true;
        p->started = true;
        p->sent = now;
        return;
    }
    if (check) {
        out[0] = QUERY;
        put(out + 1, p->nonce, 8);
        if (p->send(p->ctx, out, 9)) p->query_queued = true;
    } else if (pull) {
        if (p->attempts >= TRIES) {
            fw_peer_stop(p);
            return;
        }
        address(out, READ, p->source, p->nonce);
        put(out + ADDRESS, p->install->offset, 4);
        put(out + HEADER, p->challenge, 8);
        memcpy(out + READ_BODY, p->install->incoming.bytes, FW_SIGNED);
        p->send(p->ctx, out, READ_BODY + FW_SIGNED);
    } else return;
    ++p->attempts;
    p->started = true;
    p->sent = p->requested = now;
    p->pull_turn = false;
}
