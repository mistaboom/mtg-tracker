#include "fw_peer.h"
#include <string.h>

// Within the group envelope, v1 uses OFFER + exact manifest, or
// READ/DATA + destination u64 + digest prefix[8] + offset u32 [+ bytes].
// The prefix routes stale packets. Only the installer authenticates content.
enum {
    OFFER = 0x11, READ = 0x12, DATA = 0x13, HEADER = 21, TAG = 48,
    PERIOD = 5000, GAP = 20, RETRY = 450, TRIES = 5, WAIT = 30000,
};
_Static_assert(HEADER + FW_CHUNK <= GROUP_MESSAGE_MAX, "Block fits group payload");
_Static_assert(1 + FW_MANIFEST <= GROUP_MESSAGE_MAX, "Offer fits group payload");

static uint64_t get(const uint8_t *p, unsigned n)
{
    uint64_t x = 0;
    for (unsigned i = 0; i < n; ++i) x |= (uint64_t)p[i] << (8 * i);
    return x;
}

static void address(uint8_t *out, uint8_t kind, uint64_t id, const fw_manifest_t *m, uint32_t off)
{
    out[0] = kind;
    for (unsigned i = 0; i < 8; ++i) out[i + 1] = id >> (8 * i);
    memcpy(out + 9, m->bytes + TAG, 8);
    for (unsigned i = 0; i < 4; ++i) out[i + 17] = off >> (8 * i);
}

static size_t block(const fw_manifest_t *m, uint32_t off)
{
    uint32_t size = fw_length(m);
    if (off >= size || off % FW_CHUNK) return 0;
    return size - off < FW_CHUNK ? size - off : FW_CHUNK;
}

void fw_peer_init(fw_peer_t *p, fw_install_t *i, uint64_t self, fw_peer_send_fn send, void *ctx)
{
    *p = (fw_peer_t){.install = i, .self = self, .send = send, .ctx = ctx};
}

void fw_peer_reset(fw_peer_t *p)
{
    if (p->downloading) fw_cancel(p->install);
    fw_peer_init(p, p->install, p->self, p->send, p->ctx);
}

// One queued read per client. Replace departed identities when the roster
// turns over. Never evict the current download's retry state.
static fw_remote_t *remote(fw_peer_t *p, uint64_t id)
{
    fw_remote_t *free = NULL;
    for (unsigned j = 0; j < GROUP_PEERS; ++j) {
        fw_remote_t *r = &p->remote[j];
        if (r->id == id) return r;
        if (!r->id || (!free && r->id != p->source && !r->requested)) free = r;
    }
    if (free) *free = (fw_remote_t){.id = id};
    return free;
}

static void lost(fw_peer_t *p)
{
    fw_remote_t *r = remote(p, p->source);
    if (r) {
        if (r->failures < 5) ++r->failures;
        r->failed_at = p->now;
    }
    p->source = 0;
    p->attempts = 0;
    p->orphaned = p->now;
    p->downloading = p->install->writing;
}

static void offered(fw_peer_t *p, uint64_t from, const uint8_t *bytes)
{
    fw_install_t *i = p->install;
    if (p->source) return;
    fw_remote_t *r = remote(p, from);
    if (!r || (r->failures && p->now - r->failed_at < (15000u << r->failures))) return;

    fw_manifest_t m;
    memcpy(m.bytes, bytes, FW_MANIFEST);
    if (p->downloading) {
        // Resume the same signed bytes from another healthy copy. A
        // different valid signature over the identical release is fine.
        if (memcmp(m.bytes, i->incoming.bytes, FW_SIGNED)) return;
    } else {
        if (fw_version(&m) <= fw_version(&i->running) || i->writing) return;
        // Limit costly signature checks for repeated untrusted offers.
        if (p->checking && p->now - p->checked < 500) return;
        p->checking = true;
        p->checked = p->now;
        if (!fw_offer(i, &m)) return;
    }
    p->source = from;
    p->attempts = 0;
    p->downloading = true;
}

void fw_peer_receive(fw_peer_t *p, uint64_t from, const uint8_t *b, size_t len)
{
    fw_install_t *i = p->install;
    if (!i->healthy || i->restarting || !from || from == p->self || !b || !len) return;
    if (*b == OFFER && len == 1 + FW_MANIFEST) {
        offered(p, from, b + 1);
        return;
    }
    if (len < HEADER || get(b + 1, 8) != p->self) return;
    uint32_t off = get(b + 17, 4);
    if (*b == READ && len == HEADER && !memcmp(b + 9, i->running.bytes + TAG, 8) &&
        block(&i->running, off)) {
        fw_remote_t *r = remote(p, from);
        if (r) {
            r->requested = true;
            r->offset = off;
        }
    } else if (*b == DATA && from == p->source && p->attempts && off == i->offset &&
               !memcmp(b + 9, i->incoming.bytes + TAG, 8) &&
               len > HEADER && len - HEADER == block(&i->incoming, off)) {
        p->attempts = 0;
        if (!fw_feed(i, off, b + HEADER, len - HEADER)) {
            fw_cancel(i);
            lost(p);
        } else if (!i->writing) {
            fw_remote_t *r = remote(p, from);
            if (r) r->failures = 0;
            p->downloading = false;
            p->source = 0;
        }
    }
}

static bool reply(fw_peer_t *p, uint8_t *out)
{
    for (unsigned j = 0; j < GROUP_PEERS; ++j) {
        fw_remote_t *r = &p->remote[p->next];
        p->next = (p->next + 1) % GROUP_PEERS;
        if (!r->requested) continue;
        r->requested = false;
        size_t n = block(&p->install->running, r->offset);
        address(out, DATA, r->id, &p->install->running, r->offset);
        if (n && fw_serve(p->install, r->offset, out + HEADER, n))
            p->send(p->ctx, out, HEADER + n);
        return true;
    }
    return false;
}

void fw_peer_tick(fw_peer_t *p, uint32_t now)
{
    fw_install_t *i = p->install;
    p->now = now;
    if (!i->healthy || i->restarting) return;
    if (p->downloading && !p->source && now - p->orphaned >= WAIT) {
        fw_cancel(i);
        p->downloading = false;
    }
    if (p->started && now - p->sent < GAP) return;

    // At most one packet per tick, even after a long pause. Alternate
    // inbound and outbound work, and stagger discovery and retries by ID.
    uint8_t out[GROUP_MESSAGE_MAX];
    if (!p->started || now - p->advertised >= PERIOD + p->self * 137 % 997) {
        out[0] = OFFER;
        memcpy(out + 1, i->running.bytes, FW_MANIFEST);
        p->send(p->ctx, out, 1 + FW_MANIFEST);
        p->advertised = now;
        p->started = true;
    } else {
        bool pull = p->source && (!p->attempts || now - p->requested >= RETRY + p->self * 37 % 127);
        if ((!pull || !p->pull_turn) && reply(p, out)) {
            p->pull_turn = true;
        } else if (pull) {
            if (p->attempts >= TRIES) {
                lost(p);
                return;
            }
            address(out, READ, p->source, &i->incoming, i->offset);
            p->send(p->ctx, out, HEADER);
            ++p->attempts; // local queue rejection also consumes a bounded attempt
            p->requested = now;
            p->pull_turn = false;
        } else return;
    }
    p->sent = now;
}
