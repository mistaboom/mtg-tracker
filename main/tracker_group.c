#include "tracker_group.h"
#include <string.h>

// Broadcast envelopes use the transport's source address. The random group
// ID separates tables with identical labels. These public messages confer
// no private trust. Secure Join gates adoption separately on newer devices.
enum {
    VERSION = GROUP_WIRE_VERSION, SNAPSHOT = 1, REQUEST, REPLY, LEAVE, MESSAGE = GROUP_WIRE_MESSAGE,
    HEADER = GROUP_WIRE_HEADER, RECORD = 19, STORE_HEADER = 28 + GROUP_NAME_MAX,
    PERIOD_MS = 2000, EXPIRE_MS = 9000,
};
_Static_assert(HEADER + 2 + GROUP_MESSAGE_MAX == GROUP_FRAME_MAX, "Application payload bound");
_Static_assert(HEADER + 16 + GROUP_NAME_MAX + 1 + RECORD * PREF_COUNT <= GROUP_FRAME_MAX,
               "Shared snapshot must fit a single join reply");
_Static_assert(STORE_HEADER + 1 + RECORD * PREF_COUNT <= GROUP_STORE_MAX,
               "Persistent preferences must fit the atomic blob");

// Wire header: MG, version, kind, group u64. REQUEST adds a ticket u64.
// REPLY adds target u64 and ticket u64 before the usual SNAPSHOT body.
// A snapshot holds the padded name and a counted record list. LEAVE has no
// body. MESSAGE adds topic u16 and opaque bytes, outside preference handling.
// Disk header: MS, version, reserved, current group ID, pending group ID,
// clock (also the pending ticket), padded name. Records follow on disk too.
// Each record is ID u16, value u8, counter u64, original writer u64.
//
// Explicit little-endian fields keep flash and radio independent of C ABI,
// pointer width, padding and registry order.
static uint64_t read64(const uint8_t *p)
{
    uint64_t n = 0;
    for (unsigned i = 0; i < 8; ++i) n |= (uint64_t)p[i] << (8 * i);
    return n;
}

static void write64(uint8_t *p, uint64_t n)
{
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(n >> (8 * i));
}

static uint16_t read16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (unsigned)p[1] << 8);
}

static void write16(uint8_t *p, uint16_t n)
{
    p[0] = (uint8_t)n;
    p[1] = (uint8_t)(n >> 8);
}

static bool valid_name(const char *name)
{
    if (!name || !*name) return false;
    for (unsigned i = 0; name[i]; ++i)
        if (i >= GROUP_NAME_MAX || name[i] < ' ' || name[i] > '~') return false;
    return true;
}

static unsigned slot(uint16_t id)
{
    for (unsigned i = 0; i < PREF_COUNT; ++i)
        if (pref_at(i)->id == id) return i;
    return PREF_COUNT;
}

uint8_t group_value(const tracker_group_t *g, uint16_t id)
{
    unsigned i = slot(id);
    return i < PREF_COUNT ? g->saved.prefs[i].value : 0;
}

bool group_active(const tracker_group_t *g)
{
    return g->device && (g->discovering || g->saved.id || g->saved.joining);
}

unsigned group_peer_count(const tracker_group_t *g)
{
    unsigned n = 0;
    for (unsigned i = 0; i < GROUP_PEERS; ++i)
        n += g->peers[i].id && !g->peers[i].reserved;
    return n;
}

static size_t encode_records(const group_saved_t *s, uint8_t *out, bool wire)
{
    uint8_t *p = out + 1;
    *out = 0;
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        const preference_t *def = pref_at(i);
        const group_pref_t *v = &s->prefs[i];
        if (wire && (!def->shared || !v->counter)) continue;
        write16(p, def->id);
        p[2] = v->value;
        write64(p + 3, v->counter);
        write64(p + 11, v->writer);
        p += RECORD;
        ++*out;
    }
    return (size_t)(p - out);
}

static bool newer(group_pref_t a, group_pref_t b)
{
    return a.counter > b.counter || (a.counter == b.counter && a.writer > b.writer);
}

// Decode into a tentative copy. No partial writes on malformed packets.
// Unversioned values only exist on disk (standalone, local, or newly added).
static bool decode_records(group_saved_t *s, const uint8_t *p, size_t len, bool wire, bool *changed)
{
    if (!len || len != 1u + RECORD * p[0]) return false;
    unsigned count = *p++;
    bool seen[PREF_COUNT] = {false};
    for (; count; --count, p += RECORD) {
        unsigned i = slot(read16(p));
        const preference_t *def = pref_at(i);
        if (!def || (wire && !def->shared)) continue;
        group_pref_t v = {.value = p[2], .counter = read64(p + 3), .writer = read64(p + 11)};
        if (seen[i] || (wire && !v.counter) ||
            ((v.counter == 0) != (v.writer == 0)) || v.counter == UINT64_MAX) return false;
        seen[i] = true;
        if (!wire && (v.counter > s->clock || (v.counter && (!s->id || !def->shared))))
            return false;
        if (!def->valid(v.value)) {
            // A newer local option (such as an unfamiliar font) must not
            // prevent restoring the rest of the device's settings.
            if (def->shared) return false;
            v.value = def->default_value;
        }
        if (!wire || newer(v, s->prefs[i])) {
            s->prefs[i] = v;
            if (v.counter > s->clock) s->clock = v.counter;
            *changed = true;
        }
    }
    return true;
}

// Require the original shared fields for admission and for restored members.
// Later optional fields may be absent on older firmware. They remain
// unversioned and cannot overwrite an existing value elsewhere in the group.
static bool complete(const group_saved_t *s)
{
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        const preference_t *def = pref_at(i);
        if (def->shared && def->required_on_join && !s->prefs[i].counter) return false;
    }
    return true;
}

static void storage_error(tracker_group_t *g)
{
    if (!g->storage_error) ++g->generation;
    g->storage_error = true;
}

static bool commit(tracker_group_t *g, const group_saved_t *next)
{
    uint8_t blob[GROUP_STORE_MAX] = {'M', 'S', VERSION, 0};
    write64(blob + 4, next->id);
    write64(blob + 12, next->joining);
    write64(blob + 20, next->clock);
    memcpy(blob + 28, next->name, GROUP_NAME_MAX);
    size_t len = STORE_HEADER + encode_records(next, blob + STORE_HEADER, false);
    bool saved = g->private_store ? g->private_store(g->private_ctx, next, blob, len)
                                  : g->io.store && g->io.store(g->io.ctx, blob, len);
    if (!saved) {
        storage_error(g);
        return false;
    }
    bool apply[PREF_COUNT];
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        apply[i] = g->saved.prefs[i].value != next->prefs[i].value;
        g->known[i] = true;
    }
    g->saved = *next;
    g->storage_error = false;
    ++g->generation;
    for (unsigned i = 0; i < PREF_COUNT; ++i)
        if (apply[i] && g->io.apply) g->io.apply(g->io.ctx, pref_at(i)->id, next->prefs[i].value);
    return true;
}

bool group_checkpoint(tracker_group_t *g)
{
    return commit(g, &g->saved);
}

bool group_init(tracker_group_t *g, uint64_t device, group_io_t io,
                const uint8_t legacy[PREF_COUNT], const bool known[PREF_COUNT],
                const uint8_t *blob, size_t len)
{
    *g = (tracker_group_t){.device = device, .io = io, .due = true};
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        const preference_t *def = pref_at(i);
        bool valid = legacy && def->valid(legacy[i]);
        g->saved.prefs[i].value = valid ? legacy[i] : def->default_value;
        g->known[i] = valid && known && known[i];
    }
    if (!len) return true;
    if (!blob || len <= STORE_HEADER || len > GROUP_STORE_MAX ||
        blob[0] != 'M' || blob[1] != 'S' || blob[2] != VERSION || blob[3]) goto invalid;
    group_saved_t s = {.id = read64(blob + 4), .joining = read64(blob + 12), .clock = read64(blob + 20)};
    memcpy(s.name, blob + 28, GROUP_NAME_MAX);
    if ((s.id && s.joining) || ((s.id || s.joining) && (!s.clock || !valid_name(s.name))) ||
        s.clock == UINT64_MAX) goto invalid;
    for (unsigned i = 0; i < PREF_COUNT; ++i) s.prefs[i].value = pref_at(i)->default_value;
    bool changed = false;
    if (!decode_records(&s, blob + STORE_HEADER, len - STORE_HEADER, false, &changed)) goto invalid;
    if (s.id && !complete(&s)) goto invalid;
    g->saved = s;
    for (unsigned i = 0; i < PREF_COUNT; ++i) g->known[i] = true;
    return true;

invalid:
    storage_error(g);
    return false;
}

static void header(uint8_t *out, uint8_t kind, uint64_t id)
{
    out[0] = 'M';
    out[1] = 'G';
    out[2] = VERSION;
    out[3] = kind;
    write64(out + 4, id);
}

static bool send_frame(tracker_group_t *g, const uint8_t *frame, size_t len)
{
    return g->io.send && g->io.send(g->io.ctx, frame, len);
}

static void snapshot(tracker_group_t *g, uint64_t target, uint64_t ticket)
{
    uint8_t frame[GROUP_FRAME_MAX];
    header(frame, target ? REPLY : SNAPSHOT, g->saved.id);
    size_t n = HEADER;
    if (target) {
        write64(frame + n, target);
        write64(frame + n + 8, ticket);
        n += 16;
    }
    memcpy(frame + n, g->saved.name, GROUP_NAME_MAX);
    n += GROUP_NAME_MAX;
    n += encode_records(&g->saved, frame + n, true);
    send_frame(g, frame, n);
}

bool group_send(tracker_group_t *g, uint16_t topic, const uint8_t *data, size_t len)
{
    if (!g->device || !g->saved.id || len > GROUP_MESSAGE_MAX || (len && !data)) return false;
    uint8_t frame[GROUP_FRAME_MAX];
    header(frame, MESSAGE, g->saved.id);
    write16(frame + HEADER, topic);
    if (len) memcpy(frame + HEADER + 2, data, len);
    return send_frame(g, frame, HEADER + 2 + len);
}

static bool advance(group_saved_t *s)
{
    if (s->clock >= UINT64_MAX - 1) return false;
    ++s->clock;
    return true;
}

bool group_save(tracker_group_t *g, uint16_t id, uint8_t value)
{
    unsigned i = slot(id);
    if (i == PREF_COUNT || !pref_at(i)->valid(value)) return false;
    bool shared = pref_at(i)->shared;
    if (shared && (g->saved.joining || (g->saved.id && !g->device))) return false;
    group_saved_t s = g->saved;
    if (g->known[i] && s.prefs[i].value == value && !g->storage_error &&
        !(shared && s.id && !s.prefs[i].counter)) return true;
    if (shared && s.id) {
        if (!advance(&s)) return false;
        s.prefs[i].counter = s.clock;
        s.prefs[i].writer = g->device;
    }
    s.prefs[i].value = value;
    if (!commit(g, &s)) return false;
    if (shared && s.id) g->due = true;
    return true;
}

void group_discover(tracker_group_t *g, bool enabled)
{
    enabled = enabled && g->device && !g->saved.id && !g->saved.joining;
    if (enabled == g->discovering) return;
    g->discovering = enabled;
    memset(g->nearby, 0, sizeof(g->nearby));
    ++g->generation;
}

bool group_create(tracker_group_t *g, uint64_t fresh_id, const char *name)
{
    if (!g->device || !fresh_id || g->saved.id || g->saved.joining || !valid_name(name)) return false;
    group_saved_t s = g->saved;
    if (!advance(&s)) return false;
    s.id = fresh_id;
    memset(s.name, 0, sizeof(s.name));
    memcpy(s.name, name, strlen(name));
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        if (!pref_at(i)->shared) continue;
        s.prefs[i].counter = s.clock;
        s.prefs[i].writer = g->device;
    }
    if (!commit(g, &s)) return false;
    group_discover(g, false);
    g->due = true;
    return true;
}

bool group_join(tracker_group_t *g, uint64_t nearby_id)
{
    if (!g->discovering || !nearby_id) return false;
    for (unsigned i = 0; i < GROUP_NEARBY; ++i) {
        if (g->nearby[i].id != nearby_id) continue;
        group_saved_t s = g->saved;
        // Persist a unique request ticket. Old replies cannot complete a
        // later join after Forget, including a reboot between attempts.
        if (!advance(&s)) return false;
        s.joining = nearby_id;
        memcpy(s.name, g->nearby[i].name, sizeof(s.name));
        if (!commit(g, &s)) return false;
        group_discover(g, false);
        g->due = true;
        return true;
    }
    return false;
}

bool group_forget(tracker_group_t *g)
{
    group_saved_t s = g->saved;
    uint64_t old = s.id ? s.id : s.joining;
    if (s.id || s.joining) {
        s.id = s.joining = 0;
        memset(s.name, 0, sizeof(s.name));
        for (unsigned i = 0; i < PREF_COUNT; ++i)
            s.prefs[i].counter = s.prefs[i].writer = 0;
        if (!commit(g, &s)) return false;
    }
    group_discover(g, false);
    memset(g->peers, 0, sizeof(g->peers));
    if (old) {
        uint8_t frame[HEADER];
        header(frame, LEAVE, old);
        send_frame(g, frame, sizeof(frame));
    }
    return true;
}

static void discover(tracker_group_t *g, uint64_t id, const char *name)
{
    group_nearby_t *entry = NULL;
    for (unsigned i = 0; i < GROUP_NEARBY; ++i) {
        group_nearby_t *e = &g->nearby[i];
        if (e->id == id) {
            e->seen = g->now;
            return;
        }
        if (!e->id && !entry) entry = e;
    }
    if (!entry) return;
    entry->id = id;
    entry->seen = g->now;
    memcpy(entry->name, name, sizeof(entry->name));
    ++g->generation;
}

// A live roster, not an authoritative distributed member list. Reserve a
// slot on a join request so seven simultaneous arrivals fit without a host.
static bool peer(tracker_group_t *g, uint64_t source, uint8_t kind)
{
    group_peer_t *empty = NULL;
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        group_peer_t *p = &g->peers[i];
        if (!p->id) empty = p;
        if (p->id != source) continue;
        if (kind == LEAVE) {
            p->id = 0;
            ++g->generation;
        } else {
            if (p->reserved && kind != REQUEST) {
                p->reserved = false;
                ++g->generation;
            }
            p->seen = g->now;
        }
        return true;
    }
    if (!empty || kind == LEAVE) return false;
    *empty = (group_peer_t){.id = source, .seen = g->now, .reserved = kind == REQUEST};
    ++g->generation;
    return true;
}

void group_tick(tracker_group_t *g, uint32_t ms)
{
    g->now = ms;
    if (!group_active(g)) return;
    for (unsigned i = 0; i < GROUP_NEARBY; ++i) {
        if (g->nearby[i].id && ms - g->nearby[i].seen >= EXPIRE_MS) {
            g->nearby[i].id = 0;
            ++g->generation;
        }
    }
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        if (g->peers[i].id && ms - g->peers[i].seen >= EXPIRE_MS) {
            g->peers[i].id = 0;
            ++g->generation;
        }
    }
    // Stagger periodic full snapshots by device. They double as discovery
    // beacons and repair packet loss, without acknowledgments or merge echoes.
    uint32_t period = PERIOD_MS + (uint32_t)(g->device * 137 % 501);
    if (!g->due && ms - g->last_tx < period) return;
    g->last_tx = ms;
    g->due = false;
    if (g->saved.id) snapshot(g, 0, 0);
    else if (g->saved.joining && !g->admission_pending) {
        uint8_t frame[HEADER + 8];
        header(frame, REQUEST, g->saved.joining);
        write64(frame + HEADER, g->saved.clock);
        send_frame(g, frame, sizeof(frame));
    }
}

void group_receive(tracker_group_t *g, uint64_t source, const uint8_t *frame, size_t len)
{
    if (!group_active(g) || !source || source == g->device || !frame) return;
    if (len >= 2 && len <= GROUP_FRAME_MAX && frame[0] == 'M' && frame[1] != 'G' &&
        g->private_receive) {
        g->private_receive(g->private_ctx, source, frame, len);
        return;
    }
    if (len < HEADER || len > GROUP_FRAME_MAX ||
        frame[0] != 'M' || frame[1] != 'G' || frame[2] != VERSION) return;
    uint64_t id = read64(frame + 4);
    if (!id) return;
    uint8_t kind = frame[3];
    const uint8_t *p = frame + HEADER;
    len -= HEADER;
    bool adopting = kind == REPLY;
    if (adopting) {
        if (g->admission_pending || id != g->saved.joining || len < 16 || read64(p) != g->device ||
            read64(p + 8) != g->saved.clock) return;
        p += 16;
        len -= 16;
    } else if (id == g->saved.id) {
        switch (kind) {
        case REQUEST:
            if (len == 8 && read64(p) && peer(g, source, kind)) snapshot(g, source, read64(p));
            return;
        case LEAVE:
            if (!len) peer(g, source, kind);
            return;
        case MESSAGE:
            if (len >= 2 && g->io.message && peer(g, source, kind))
                g->io.message(g->io.ctx, source, read16(p), p + 2, len - 2);
            return;
        case SNAPSHOT:
            break;
        default:
            return;
        }
    } else if (!g->discovering || kind != SNAPSHOT) return;

    if (len <= GROUP_NAME_MAX) return;
    char name[GROUP_NAME_MAX + 1] = {0};
    memcpy(name, p, GROUP_NAME_MAX);
    if (!valid_name(name)) return;
    group_saved_t s = g->saved;
    if (adopting) {
        s.id = id;
        s.joining = 0;
        memcpy(s.name, name, sizeof(s.name));
        // Missing future fields stay unversioned until first learned or saved.
        // No pre-join shared value can enter this group's snapshots.
        for (unsigned i = 0; i < PREF_COUNT; ++i)
            if (pref_at(i)->shared) s.prefs[i] = (group_pref_t){.value = pref_at(i)->default_value};
    }
    bool changed = false;
    if (!decode_records(&s, p + GROUP_NAME_MAX, len - GROUP_NAME_MAX, true, &changed)) return;
    if (g->discovering) {
        if (complete(&s)) discover(g, id, name);
    } else if (adopting) {
        if (!complete(&s) || !commit(g, &s)) return;
        peer(g, source, kind);
        g->due = true;
    } else if (peer(g, source, kind) && changed) {
        commit(g, &s);
    }
}
