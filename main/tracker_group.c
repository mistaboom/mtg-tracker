#include "group_shutdown_internal.h"
#include "preference_clock.h"
#include <string.h>

// Application messages and Leave retain their original envelope. Settings
// use a distinct version so a v1 relay cannot silently strip edit metadata.
enum {
    VERSION = GROUP_SETTINGS_VERSION, SNAPSHOT = 1, REQUEST, REPLY, LEAVE, MESSAGE = GROUP_WIRE_MESSAGE,
    HEADER = GROUP_WIRE_HEADER, LEGACY_RECORD = 19, RECORD = GROUP_RECORD_SIZE,
    LEGACY_HEADER = 28 + GROUP_NAME_MAX, MS2_HEADER = LEGACY_HEADER + 3,
    STORE_HEADER = MS2_HEADER + 1, HAS_DELIVERY = 1, HAS_THEME_HISTORY = 2,
    DELIVERY_BYTES = GROUP_PEERS * 8 + 2,
    PERIOD_MS = 2000, EXPIRE_MS = 9000,
};
_Static_assert(HEADER + 2 + GROUP_MESSAGE_MAX == GROUP_FRAME_MAX, "Application payload bound");
_Static_assert(GROUP_REPLY_MAX <= GROUP_FRAME_MAX,
               "Shared snapshot must fit a single join reply");
_Static_assert(STORE_HEADER + DELIVERY_BYTES + 1 + RECORD * PREF_COUNT <= GROUP_STORE_MAX,
               "Persistent preferences must fit the atomic blob");

// All integers are little endian. MG carries kind and group ID. A reply
// prefixes target and ticket to the snapshot (name, counted records).
// MS keeps the old IDs, ticket/clock and name, then local restore values
// and radio flags. HAS_THEME_HISTORY repurposes the old restore byte for
// the newest prior theme and appends the older one before optional delivery.
// Disk and radio share one lossless record codec.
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

const group_pref_t *group_revision(const tracker_group_t *g, uint16_t id)
{
    unsigned i = slot(id);
    return i < PREF_COUNT ? &g->saved.prefs[i] : NULL;
}

// Two 40-bit fields give 4 ms resolution across the entire RTC century.
// The early range is reserved for a synchronized, group-relative timeline.
// Neither relative time nor an inherited causal floor is a UTC observation.
static bool public_membership(const tracker_group_t *g)
{
    // A migrated board can still have a table ID but no pairing secret.
    // Keep those tables on logical ordering. Their broadcasts cannot vouch
    // for clock evidence. Headless transports supply their own trust boundary.
    return g->saved.id && g->private_store && !g->auth_tag;
}

static uint64_t sample(const tracker_group_t *g)
{
    if (public_membership(g)) return 0;
    uint64_t t = g->io.edit_time ? g->io.edit_time(g->io.ctx) : 0;
    return t >= PREF_TIME_RELATIVE && t < PREF_TIME_END ? t - t % 4 : 0;
}

static void put_time(uint8_t *p, uint64_t ms, bool human)
{
    uint64_t n = ms ? (ms - PREF_TIME_RELATIVE) / 4 + 2 : human;
    for (unsigned i = 0; i < 5; ++i) p[i] = (uint8_t)(n >> (8 * i));
}

static bool get_time(const uint8_t *p, uint64_t *ms, bool *human)
{
    uint64_t n = 0;
    for (unsigned i = 0; i < 5; ++i) n |= (uint64_t)p[i] << (8 * i);
    if (human) *human = n != 0;
    else if (n == 1) return false;
    *ms = n < 2 ? 0 : PREF_TIME_RELATIVE + (n - 2) * 4;
    return *ms < PREF_TIME_END;
}

static void encode_record(uint8_t *p, uint16_t id, const group_pref_t *v)
{
    write16(p, id);
    p[2] = v->value;
    write64(p + 3, v->counter);
    write64(p + 11, v->writer);
    put_time(p + 19, v->order_ms, v->human);
    put_time(p + 24, v->edited_ms, false);
}

static size_t encode_records(const group_saved_t *s, uint8_t *out, bool wire)
{
    uint8_t *p = out + 1;
    *out = 0;
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        const preference_t *def = pref_at(i);
        const group_pref_t *v = &s->prefs[i];
        if (wire && !def->shared) continue;
        encode_record(p, def->id, v);
        p += RECORD;
        ++*out;
    }
    return (size_t)(p - out);
}

// A single lexicographic order even across missing clocks and corrections.
// Never switch comparators based on the pair being compared. The last fields
// also settle conflicting copies after a restored/duplicated writer identity.
static int compare(const group_pref_t *a, const group_pref_t *b)
{
#define CMP(field) if (a->field != b->field) return a->field > b->field ? 1 : -1
    CMP(human);
    CMP(order_ms);
    CMP(counter);
    CMP(writer);
    CMP(edited_ms);
    CMP(value);
#undef CMP
    return 0;
}

uint8_t group_restore_theme(const tracker_group_t *g)
{
    const uint8_t choices[] = {group_value(g, PREF_THEME), g->saved.prior_themes[0], g->saved.prior_themes[1]};
    for (unsigned i = 0; i < sizeof(choices); ++i)
        if (choices[i] != MTG_THEME_BLACKOUT_LOTUS && mtg_theme_valid(choices[i])) return choices[i];
    return MTG_THEME_DEFAULT;
}

// Work only on the tentative save. On load there is no preceding change,
// so just compact the stored IDs, dropping invalid, repeated and current IDs.
static void remember(group_saved_t *s, uint8_t previous_theme)
{
    uint8_t level = s->prefs[slot(PREF_BRIGHTNESS)].value;
    uint8_t theme = s->prefs[slot(PREF_THEME)].value;
    // Only an above-Eco commit replaces the restore level. If the Eco
    // ceiling changes, an obsolete hint must not invalidate the whole record.
    s->restore_brightness = pref_restore_brightness(level > DEVICE_ECO_MAX ? level : s->restore_brightness);
    const uint8_t choices[] = {previous_theme, s->prior_themes[0], s->prior_themes[1]};
    s->prior_themes[0] = s->prior_themes[1] = MTG_THEME_INVALID;
    unsigned count = 0;
    for (unsigned i = 0; i < sizeof(choices) && count < 2; ++i) {
        uint8_t id = choices[i];
        if (id != theme && id != s->prior_themes[0] && mtg_theme_valid(id)) s->prior_themes[count++] = id;
    }
}

static void start_radio_revision(group_saved_t *s, bool pending, bool origin)
{
    // Keep only the authenticated roster. Authorization, replies and
    // decisions are scoped to this exact winner and membership.
    group_delivery_t next = {.origin = origin};
    memcpy(next.known, s->delivery.known, sizeof(next.known));
    s->delivery = next;
    s->radio_pending = pending;
}

static bool radio_enabled(const group_saved_t *s)
{
    return !s->radio_local_off && (s->radio_pending || s->prefs[slot(PREF_RADIO)].value);
}

bool group_radio_enabled(const tracker_group_t *g) { return radio_enabled(&g->saved); }

static bool future(uint64_t t, uint64_t now)
{
    return now && (now >= PREF_TIME_UTC) == (t >= PREF_TIME_UTC) && t > now + 300000;
}

typedef enum { DISK_V1, DISK, DISCOVERY, ADOPT, MERGE, PUBLIC_MERGE } decode_mode_t;

// Work on a tentative copy. The caller publishes it only after durability.
// Presence, not a synthetic revision, makes a factory value valid on Join.
static bool decode_records(group_saved_t *s, const uint8_t *p, size_t len,
                           decode_mode_t mode, uint64_t now, bool *changed)
{
    bool legacy = mode == DISK_V1, wire = !legacy && mode != DISK;
    bool merging = mode == MERGE || mode == PUBLIC_MERGE;
    unsigned stride = legacy ? LEGACY_RECORD : RECORD;
    if (!len || len != 1u + stride * p[0]) return false;
    unsigned count = *p++;
    bool seen[PREF_COUNT] = {false};
    for (; count; --count, p += stride) {
        unsigned i = slot(read16(p));
        const preference_t *def = pref_at(i);
        if (!def || (wire && !def->shared)) continue;
        group_pref_t v = {.value = p[2], .counter = read64(p + 3), .writer = read64(p + 11)};
        if (seen[i] || ((v.counter == 0) != (v.writer == 0)) || v.counter == UINT64_MAX) return false;
        seen[i] = true;
        if (!legacy && (!get_time(p + 19, &v.order_ms, &v.human) ||
                        !get_time(p + 24, &v.edited_ms, NULL) || v.edited_ms > v.order_ms ||
                        (v.human && !v.counter))) return false;
        if (!wire && (v.counter > s->clock || (v.counter && !def->shared) ||
                      (legacy && v.counter && !s->id))) return false;
        if (!def->valid(v.value)) {
            // Old Font was local. Preserve the previous safe fallback for
            // unknown local options without altering an authored record.
            if (v.counter || (def->shared && !(legacy && def->id == PREF_FONT))) return false;
            v.value = def->default_value;
        }
        if (mode == PUBLIC_MERGE && (v.order_ms || def->id == PREF_RADIO)) continue;
        // A suspect clock on one key must not starve unrelated edits. A
        // previously accepted floor can survive a large backward correction,
        // but a newly claimed observation must still pass the future check.
        bool inherited = merging && v.order_ms == s->prefs[i].order_ms;
        if (future(v.edited_ms, now) || (!inherited && future(v.order_ms, now))) {
            if (mode == ADOPT) return false;
            continue;
        }
        // Unedited baselines are offered to new joiners. Two migrated local
        // fonts keep their original values until somebody actually edits one.
        if (merging && (!v.counter || compare(&v, &s->prefs[i]) <= 0)) continue;
        s->prefs[i] = v;
        if (wire && def->id == PREF_RADIO) start_radio_revision(s, !v.value, false);
        if (v.counter > s->clock) s->clock = v.counter;
        *changed = true;
    }
    if (mode == ADOPT || mode == DISCOVERY || (!wire && s->id)) {
        for (unsigned i = 0; i < PREF_COUNT; ++i) {
            const preference_t *def = pref_at(i);
            if (def->shared && def->required_on_join &&
                (!seen[i] || (legacy && !s->prefs[i].counter))) return false;
        }
    }
    return true;
}

static void storage_error(tracker_group_t *g)
{
    if (!g->storage_error) ++g->generation;
    g->storage_error = true;
}

static void save_delivery(uint8_t *p, const group_delivery_t *d)
{
    *p++ = d->origin | d->armed << 1 | d->partial << 2 | d->finish << 3 | d->overflow << 4 | d->deferred << 5;
    *p++ = d->confirmed;
    for (unsigned i = 0; i < GROUP_PEERS; ++i) write64(p + 8*i, d->known[i]);
}

static bool load_delivery(group_delivery_t *d, const uint8_t *p, uint64_t device)
{
    uint8_t flags = *p++;
    d->origin = flags & 1;
    d->armed = flags & 2;
    d->partial = flags & 4;
    d->finish = flags & 8;
    d->overflow = flags & 16;
    d->deferred = flags & 32;
    d->confirmed = *p++;
    if (flags > 63 || (d->deferred && !d->partial) || (d->armed && d->origin) || (d->partial && d->finish) ||
        (d->confirmed && !d->origin) || (d->confirmed >> GROUP_PEERS)) return false;
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        uint64_t id = d->known[i] = read64(p + 8*i);
        if (id == device || (!id && (d->confirmed & (1u << i)))) return false;
        for (unsigned j = 0; id && j < i; ++j) if (d->known[j] == id) return false;
    }
    return true;
}

bool group_commit(tracker_group_t *g, const group_saved_t *next)
{
    uint8_t blob[GROUP_STORE_MAX] = {'M', 'S', VERSION, HAS_THEME_HISTORY};
    write64(blob + 4, next->id);
    write64(blob + 12, next->joining);
    write64(blob + 20, next->clock);
    memcpy(blob + 28, next->name, GROUP_NAME_MAX);
    blob[LEGACY_HEADER] = next->restore_brightness;
    blob[LEGACY_HEADER + 1] = next->prior_themes[0];
    blob[LEGACY_HEADER + 2] = next->radio_local_off | (next->radio_pending << 1);
    blob[MS2_HEADER] = next->prior_themes[1];
    size_t len = STORE_HEADER;
    if (next->id || next->delivery.partial || next->delivery.finish) {
        blob[3] |= HAS_DELIVERY;
        save_delivery(blob + len, &next->delivery);
        len += DELIVERY_BYTES;
    }
    len += encode_records(next, blob + len, false);
    bool saved = g->private_store ? g->private_store(g->private_ctx, next, blob, len)
                                  : g->io.store && g->io.store(g->io.ctx, blob, len);
    if (!saved) {
        storage_error(g);
        return false;
    }
    bool apply[PREF_COUNT];
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        apply[i] = pref_at(i)->id == PREF_RADIO ? radio_enabled(&g->saved) != radio_enabled(next)
                                              : g->saved.prefs[i].value != next->prefs[i].value;
    }
    if (g->saved.id != next->id) ++g->membership;
    if (g->saved.id != next->id || !radio_enabled(next) || next->radio_pending)
        memset(&g->power_off, 0, sizeof(g->power_off));
    unsigned radio = slot(PREF_RADIO);
    if (g->saved.id != next->id || compare(&g->saved.prefs[radio], &next->prefs[radio]) ||
        (g->saved.delivery.partial && !next->delivery.partial))
        memset(&g->shutdown, 0, sizeof(g->shutdown));
    g->saved = *next;
    g->storage_error = false;
    ++g->generation;
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        if (!apply[i] || !g->io.apply) continue;
        uint16_t id = pref_at(i)->id;
        g->io.apply(g->io.ctx, id, id == PREF_RADIO ? radio_enabled(next) : next->prefs[i].value);
    }
    return true;
}

bool group_checkpoint(tracker_group_t *g)
{
    return group_commit(g, &g->saved);
}

bool group_init(tracker_group_t *g, uint64_t device, group_io_t io,
                const uint8_t legacy[PREF_COUNT], const uint8_t *blob, size_t len)
{
    *g = (tracker_group_t){.device = device, .io = io, .due = true};
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        const preference_t *def = pref_at(i);
        bool valid = legacy && def->valid(legacy[i]);
        g->saved.prefs[i].value = valid ? legacy[i] : def->default_value;
    }
    g->saved.restore_brightness = DEVICE_BRIGHTNESS_MAX;
    g->saved.prior_themes[0] = g->saved.prior_themes[1] = MTG_THEME_INVALID;
    remember(&g->saved, MTG_THEME_INVALID);
    if (!len) return true;
    if (!blob || len <= LEGACY_HEADER || len > GROUP_STORE_MAX ||
        blob[0] != 'M' || blob[1] != 'S' || (blob[2] != 1 && blob[2] != VERSION)) goto invalid;
    bool legacy_disk = blob[2] == 1;
    if ((legacy_disk && blob[3]) || (blob[3] & ~(HAS_DELIVERY | HAS_THEME_HISTORY))) goto invalid;
    bool history = blob[3] & HAS_THEME_HISTORY;
    size_t offset = legacy_disk ? LEGACY_HEADER : history ? STORE_HEADER : MS2_HEADER;
    if (len <= offset) goto invalid;
    group_saved_t s = {.id = read64(blob + 4), .joining = read64(blob + 12),
                       .clock = read64(blob + 20), .restore_brightness = DEVICE_BRIGHTNESS_MAX,
                       .prior_themes = {MTG_THEME_INVALID, MTG_THEME_INVALID}};
    if (blob[3] & HAS_DELIVERY) {
        if (len <= offset + DELIVERY_BYTES ||
            !load_delivery(&s.delivery, blob + offset, device)) goto invalid;
        offset += DELIVERY_BYTES;
    }
    memcpy(s.name, blob + 28, GROUP_NAME_MAX);
    if ((s.id && s.joining) || ((s.id || s.joining) && (!s.clock || !valid_name(s.name))) ||
        s.clock == UINT64_MAX) goto invalid;
    for (unsigned i = 0; i < PREF_COUNT; ++i) s.prefs[i].value = pref_at(i)->default_value;
    bool changed = false;
    if (!decode_records(&s, blob + offset, len - offset, legacy_disk ? DISK_V1 : DISK, 0, &changed)) goto invalid;
    if (!legacy_disk) {
        s.restore_brightness = blob[LEGACY_HEADER];
        s.prior_themes[0] = blob[LEGACY_HEADER + 1];
        if (history) s.prior_themes[1] = blob[MS2_HEADER];
        uint8_t flags = blob[LEGACY_HEADER + 2];
        s.radio_local_off = flags & 1;
        s.radio_pending = flags & 2;
        if (flags > 3 || (s.radio_pending && s.prefs[slot(PREF_RADIO)].value)) goto invalid;
    }
    const group_pref_t *radio = &s.prefs[slot(PREF_RADIO)];
    if ((s.delivery.origin && radio->writer != device) ||
        ((s.delivery.origin || s.delivery.armed || s.delivery.finish || s.delivery.partial) &&
         (!radio->human || radio->value))) goto invalid;
    remember(&s, MTG_THEME_INVALID);
    g->saved = s;
    return true;

invalid:
    storage_error(g);
    return false;
}

static void header(uint8_t *out, uint8_t kind, uint64_t id)
{
    out[0] = 'M';
    out[1] = 'G';
    out[2] = kind == MESSAGE || kind == LEAVE ? GROUP_WIRE_VERSION : VERSION;
    out[3] = kind;
    write64(out + 4, id);
}

static bool send_frame(tracker_group_t *g, const uint8_t *frame, size_t len)
{
    return g->io.send && g->io.send(g->io.ctx, frame, len);
}

static bool send_settings(tracker_group_t *g, uint8_t frame[GROUP_FRAME_MAX], size_t n)
{
    if (g->auth_tag) {
        if (n + GROUP_TAG_SIZE > GROUP_FRAME_MAX ||
            !g->auth_tag(g->private_ctx, g->device, frame, n, frame + n)) return false;
        n += GROUP_TAG_SIZE;
    }
    return send_frame(g, frame, n);
}

static bool authenticated(const tracker_group_t *g, uint64_t source, const uint8_t *frame, size_t *len)
{
    if (!g->auth_tag) return true;
    if (*len < HEADER + GROUP_TAG_SIZE) return false;
    *len -= GROUP_TAG_SIZE;
    uint8_t tag[GROUP_TAG_SIZE], difference = 0;
    if (!g->auth_tag(g->private_ctx, source, frame, *len, tag)) return false;
    for (unsigned i = 0; i < GROUP_TAG_SIZE; ++i) difference |= tag[i] ^ frame[*len + i];
    return difference == 0;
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
    send_settings(g, frame, n);
}

bool group_send(tracker_group_t *g, uint16_t topic, const uint8_t *data, size_t len)
{
    if (!g->device || !g->saved.id || len > GROUP_MESSAGE_MAX || (len && !data)) return false;
    uint8_t frame[GROUP_FRAME_MAX];
    header(frame, MESSAGE, g->saved.id);
    write16(frame + HEADER, topic);
    if (len) memcpy(frame + HEADER + 2, data, len);
    size_t n = HEADER + 2 + len;
    if (topic && (topic == g->io.authenticated_topic || topic == g->io.authenticated_extra)) {
        if (!g->auth_tag || n + GROUP_TAG_SIZE > sizeof frame ||
            !g->auth_tag(g->private_ctx, g->device, frame, n, frame + n)) return false;
        n += GROUP_TAG_SIZE;
    }
    return send_frame(g, frame, n);
}

static bool advance(group_saved_t *s)
{
    if (s->clock >= UINT64_MAX - 1) return false;
    ++s->clock;
    return true;
}

bool group_save_edits(tracker_group_t *g, const group_edit_t *edits, size_t count, bool local_radio_off)
{
    if (count > PREF_COUNT || (count && !edits)) return false;
    group_saved_t s = g->saved;
    bool seen[PREF_COUNT] = {false}, changed = false, publish = false, override = false;
    uint64_t now = sample(g); // One observation for the entire deliberate Save.
    for (size_t k = 0; k < count; ++k) {
        uint16_t id = edits[k].id;
        uint8_t value = edits[k].value;
        unsigned i = slot(id);
        if (i == PREF_COUNT || seen[i] || !pref_at(i)->valid(value)) return false;
        seen[i] = true;
        if (id == PREF_RADIO) {
            override = local_radio_off && !value;
            changed |= s.radio_local_off != override;
            s.radio_local_off = override;
            if (override) continue;
        }
        group_pref_t *v = &s.prefs[i];
        if (v->value == value) continue;
        if (pref_at(i)->shared) {
            if (!g->device || s.joining || !advance(&s)) return false;
            v->counter = s.clock;
            v->writer = g->device;
            v->human = true;
            v->edited_ms = now;
            if (now > v->order_ms) v->order_ms = now;
            publish = s.id != 0;
        }
        v->value = value;
        if (id == PREF_RADIO) start_radio_revision(&s, !value, !value && s.id);
        changed = true;
    }
    if (local_radio_off && !override) return false;
    if (!changed) return true;
    remember(&s, group_value(g, PREF_THEME));
    if (!group_commit(g, &s)) return false;
    if (publish) g->due = true;
    return true;
}

bool group_save(tracker_group_t *g, uint16_t id, uint8_t value)
{
    return group_save_edits(g, &(group_edit_t){id, value}, 1, false);
}

bool group_radio_matches(const tracker_group_t *g, const group_pref_t *expected)
{
    return expected && !compare(group_revision(g, PREF_RADIO), expected);
}

bool group_release_radio(tracker_group_t *g, const group_pref_t *expected)
{
    if (!group_radio_matches(g, expected) || expected->value) return false;
    if (!g->saved.radio_pending) return true;
    group_saved_t s = g->saved;
    s.radio_pending = false;
    return group_commit(g, &s);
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
    if (!group_commit(g, &s)) return false;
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
        if (!group_commit(g, &s)) return false;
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
        // Leaving invalidates the old table's delivery authority. An
        // unresolved Off still needs a local decision, even on its author.
        s.delivery = (group_delivery_t){.partial = s.radio_pending,
                                      .deferred = s.radio_pending && s.delivery.deferred};
        memset(s.name, 0, sizeof(s.name));
        if (!group_commit(g, &s)) return false;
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
        uint8_t frame[GROUP_FRAME_MAX];
        header(frame, REQUEST, g->saved.joining);
        write64(frame + HEADER, g->saved.clock);
        send_settings(g, frame, HEADER + 8);
    }
}

_Static_assert(HEADER + 1 + RECORD * PREF_SHARED_COUNT + GROUP_TAG_SIZE <= GROUP_FRAME_MAX,
               "Authenticated shutdown batch must fit");
_Static_assert(HEADER + RECORD + 8 * GROUP_PEERS + GROUP_TAG_SIZE <= GROUP_FRAME_MAX,
               "Authenticated receipt must fit");

// Reuse the same envelope, tag and canonical preference bytes. Offers carry
// every shared key so losing the ordinary snapshot cannot strand the batch.
// Replies echo the whole radio record, including both times and the writer.
bool group_shutdown_send(tracker_group_t *g, uint8_t kind)
{
    if (!g->auth_tag || !g->saved.id) return false;
    uint8_t frame[GROUP_FRAME_MAX];
    header(frame, kind, g->saved.id);
    size_t n = HEADER;
    if (kind == SHUTDOWN_OFFER) {
        n += encode_records(&g->saved, frame + n, true);
    } else {
        encode_record(frame + n, PREF_RADIO, group_revision(g, PREF_RADIO));
        n += RECORD;
        if (kind == SHUTDOWN_RECEIPT) {
            const group_delivery_t *d = &g->saved.delivery;
            for (unsigned i = 0; i < GROUP_PEERS; ++i) {
                if (!(d->confirmed & (1u << i))) continue;
                write64(frame + n, d->known[i]);
                n += 8;
            }
        }
    }
    return send_settings(g, frame, n);
}

_Static_assert(HEADER + 8 + 16 * GROUP_PEERS + GROUP_TAG_SIZE <= GROUP_FRAME_MAX,
               "Authenticated power-off grants must fit");

bool group_power_send(tracker_group_t *g, uint8_t kind)
{
    const group_power_off_t *d = &g->power_off;
    if (!group_power_off_available(g) || !d->request) return false;
    uint8_t frame[GROUP_FRAME_MAX];
    header(frame, kind, g->saved.id);
    write64(frame + HEADER, d->request);
    size_t n = HEADER + 8;
    if (kind == POWER_OFFER) {
        for (unsigned i = 0; i < GROUP_PEERS; ++i) {
            bool accepted = d->seats.confirmed & (1u << i);
            if (!accepted && !d->challenge[i]) continue;
            write64(frame + n, d->seats.known[i]);
            // Zero excludes a confirmed member even if it has since rebooted.
            write64(frame + n + 8, accepted ? 0 : d->challenge[i]);
            n += 16;
        }
    } else if (kind != POWER_CANCEL) {
        write64(frame + n, d->origin);
        write64(frame + n + 8, d->challenge[0]);
        n += 16;
    }
    return send_settings(g, frame, n);
}

static void receive_power(tracker_group_t *g, uint64_t source, uint8_t kind,
                          const uint8_t *p, size_t len)
{
    if (len < 8 || !read64(p)) return;
    uint64_t request = read64(p), challenge = 0;
    bool named = false;
    p += 8;
    len -= 8;
    if (kind == POWER_OFFER) {
        if (len % 16 || len > 16 * GROUP_PEERS) return;
        for (size_t i = 0; i < len; i += 16) {
            if (read64(p + i) != g->device) continue;
            if (named) return;
            named = true;
            challenge = read64(p + i + 8);
        }
    } else if (kind == POWER_CANCEL) {
        if (len) return;
    } else {
        if (len != 16 || read64(p) != g->device) return;
        challenge = read64(p + 8);
        if (!challenge && kind != POWER_BUSY) return;
    }
    group_power_receive(g, source, kind, request, challenge, named);
}

static void receive_shutdown(tracker_group_t *g, uint64_t source, uint8_t kind,
                             const uint8_t *p, size_t len)
{
    uint8_t exact[RECORD];
    if (kind == SHUTDOWN_OFFER) {
        group_saved_t next = g->saved;
        bool changed = false;
        if (!decode_records(&next, p, len, MERGE, sample(g), &changed)) return;
        const uint8_t *off = NULL;
        for (size_t i = 1; i < len; i += RECORD)
            if (read16(p + i) == PREF_RADIO) off = p + i;
        if (!off || off[2] || read64(off + 11) != source) return;
        // A competing offer can carry newer unrelated keys even when its
        // Off loses. Merge them, but only arm the exact winning radio edit.
        const group_pref_t *v = &next.prefs[slot(PREF_RADIO)];
        encode_record(exact, PREF_RADIO, v);
        if (next.radio_pending && v->human && !next.delivery.finish && !next.radio_local_off &&
            !memcmp(off, exact, RECORD)) {
            // A retransmission can supply authorization for a later Retry,
            // but must respect the receiver's explicit Decide later.
            changed |= !next.delivery.armed || (next.delivery.partial && !next.delivery.deferred);
            next.delivery.armed = true;
            next.delivery.partial = next.delivery.deferred;
        }
        remember(&next, group_value(g, PREF_THEME));
        changed |= group_remember_peer(g, &next, source);
        if (changed && group_commit(g, &next)) g->due = true;
        return;
    }
    encode_record(exact, PREF_RADIO, group_revision(g, PREF_RADIO));
    if (len < RECORD || memcmp(p, exact, RECORD)) return;
    if (kind == SHUTDOWN_RECEIPT) {
        if ((len - RECORD) % 8 || len > RECORD + 8 * GROUP_PEERS) return;
        bool named = false;
        for (size_t i = RECORD; i < len; i += 8) named |= read64(p + i) == g->device;
        if (!named) return;
    } else if (len != RECORD) return;
    group_shutdown_reply(g, source, kind);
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
        frame[0] != 'M' || frame[1] != 'G') return;
    uint64_t id = read64(frame + 4);
    if (!id) return;
    uint8_t kind = frame[3];
    bool settings = kind != MESSAGE && kind != LEAVE;
    if (frame[2] != (settings ? VERSION : GROUP_WIRE_VERSION)) return;
    // Verify before admitting a sender to the roster, even during discovery.
    if (kind == MESSAGE &&
        ((g->io.authenticated_topic && group_frame_topic(frame, len, g->io.authenticated_topic)) ||
         (g->io.authenticated_extra && group_frame_topic(frame, len, g->io.authenticated_extra)))) {
        if (id != g->saved.id || !g->auth_tag || !authenticated(g, source, frame, &len) ||
            len < HEADER + 2) return;
    }
    if (kind >= POWER_OFFER && kind <= POWER_CANCEL) {
        if (id == g->saved.id && group_power_off_available(g) && authenticated(g, source, frame, &len))
            receive_power(g, source, kind, frame + HEADER, len - HEADER);
        return;
    }
    if (kind >= SHUTDOWN_OFFER && kind <= SHUTDOWN_RECEIPT &&
        (!g->auth_tag || g->discovering || id != g->saved.id)) return;
    if (settings && !g->discovering) {
        if (id != g->saved.id && id != g->saved.joining) return;
        if (!authenticated(g, source, frame, &len)) return;
    }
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
        case SHUTDOWN_OFFER:
        case SHUTDOWN_SAVED:
        case SHUTDOWN_BUSY:
        case SHUTDOWN_RECEIPT:
            receive_shutdown(g, source, kind, p, len);
            return;
        case REQUEST:
            if (len == 8 && read64(p) && peer(g, source, kind)) {
                group_saved_t next = g->saved;
                if (group_remember_peer(g, &next, source)) group_commit(g, &next);
                snapshot(g, source, read64(p));
            }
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
        s.radio_pending = false;
        s.delivery = (group_delivery_t){0};
        // No pre-join shared value can enter this group's snapshots.
        for (unsigned i = 0; i < PREF_COUNT; ++i)
            if (pref_at(i)->shared) s.prefs[i] = (group_pref_t){.value = pref_at(i)->default_value};
    }
    bool changed = false;
    p += GROUP_NAME_MAX;
    len -= GROUP_NAME_MAX;
    // Discovery can display a paired beacon before learning the key. It
    // neither accepts values nor confers trust. The actual reply must verify.
    if (g->discovering && len && len == 1u + RECORD * p[0] + GROUP_TAG_SIZE) len -= GROUP_TAG_SIZE;
    decode_mode_t mode = g->discovering ? DISCOVERY : adopting ? ADOPT :
                         public_membership(g) ? PUBLIC_MERGE : MERGE;
    if (!decode_records(&s, p, len, mode, g->discovering ? 0 : sample(g), &changed)) return;
    remember(&s, group_value(g, PREF_THEME));
    if (!g->discovering && group_remember_peer(g, &s, source)) changed = true;
    if (g->discovering) {
        discover(g, id, name);
    } else if (adopting) {
        if (!group_commit(g, &s)) return;
        peer(g, source, kind);
        g->due = true;
    } else if (peer(g, source, kind) && changed) {
        group_commit(g, &s);
    }
}
