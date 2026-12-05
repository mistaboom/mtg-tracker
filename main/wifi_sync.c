#include "wifi_sync.h"
#include "preference_clock.h"

#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/constant_time.h"
#include "mbedtls/platform_util.h"
#include <stdlib.h>
#include <string.h>

// All integers are little endian. The private NVS envelope wraps the existing
// group record so a power failure during Forget cannot restore just the key.
// Profiles use fixed slots, including terminators. No padding or C ABI on wire.
enum {
    PROFILE = 33 + 6 + 1 + 1 + 65, GIFT = 48, DISK = 4 + GIFT + 2 * PROFILE,
    HEADER = 4 + 8 + 8, NONCE = 12, TAG = 16, BODY = 16 + PROFILE,
    FRAME = HEADER + NONCE + BODY + TAG
};
_Static_assert((int)FRAME <= (int)GROUP_FRAME_MAX && DISK + GROUP_STORE_MAX <= WIFI_STORE_MAX, "bounds");
_Static_assert((int)GIFT == (int)PAIR_GIFT_SIZE, "pairing key and revision floor");

static void put(uint8_t *p, uint64_t x)
{
    for (unsigned i = 0; i < 8; ++i) p[i] = x >> (8*i);
}

static uint64_t get(const uint8_t *p)
{
    uint64_t x = 0;
    for (unsigned i = 0; i < 8; ++i) x |= (uint64_t)p[i] << (8*i);
    return x;
}

static bool trusted(const wifi_saved_t *s)
{
    return memcmp(s->key, (uint8_t[32]){0}, 32) != 0;
}

_Static_assert(GROUP_REPLY_MAX + GROUP_TAG_SIZE <= GROUP_FRAME_MAX, "Paired Join must fit");

// Derive a separate MAC key from the pairing secret used for profile GCM.
// The transport address binds the relay. The record inside keeps its author.
bool wifi_auth_tag(const wifi_sync_t *w, uint64_t source, const uint8_t *frame,
                   size_t len, uint8_t tag[GROUP_TAG_SIZE])
{
    static const uint8_t label[] = "MTG group authentication v2";
    if (!trusted(&w->saved) || !source || len > GROUP_FRAME_MAX) return false;
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    uint8_t key[32], digest[32], data[8 + GROUP_FRAME_MAX];
    put(data, source);
    memcpy(data + 8, frame, len);
    bool ok = md && !mbedtls_md_hmac(md, w->saved.key, sizeof(w->saved.key), label, sizeof(label)-1, key) &&
              !mbedtls_md_hmac(md, key, sizeof(key), data, 8 + len, digest);
    if (ok) memcpy(tag, digest, GROUP_TAG_SIZE);
    mbedtls_platform_zeroize(key, sizeof(key));
    mbedtls_platform_zeroize(digest, sizeof(digest));
    return ok;
}

static bool settings_tag(void *ctx, uint64_t source, const uint8_t *frame,
                         size_t len, uint8_t tag[GROUP_TAG_SIZE])
{
    return wifi_auth_tag(ctx, source, frame, len, tag);
}

// Keep the fixed v1 profile readable on rollback and by older group relays.
// A multicast address can never identify a station's infrastructure AP.
// Old firmware preserves the record but cannot associate to this marker.
// Neither the placeholder channel nor the marker goes to the new driver.
static const uint8_t manual_bssid[6] = {0x03, 'M', 'T', 'G', 'H', 1};

static bool valid(const wifi_profile_t *p)
{
    const wifi_network_t *n = &p->network;
    if (!n->ssid[0] || n->ssid[32] || p->password[64]) return false;
    bool unpinned = !memcmp(n->bssid, (uint8_t[6]){0}, 6);
    if (n->hidden) {
        if (n->open || n->channel || !unpinned) return false;
        for (const unsigned char *c = (const unsigned char *)n->ssid; *c; ++c)
            if (*c < 32 || *c > 126) return false;
    } else if (!n->channel || n->channel > 14 || unpinned ||
               !memcmp(n->bssid, manual_bssid, 6)) return false;
    size_t len = strlen(p->password);
    if (n->open) return !len;
    if (len < 8) return false;
    for (unsigned i = 0; i < len; ++i) {
        unsigned char c = p->password[i];
        if (c < 32 || c > 126 || (len == 64 && !strchr("0123456789ABCDEFabcdef", c))) return false;
    }
    return true;
}

static void pack(uint8_t *out, const wifi_profile_t *p)
{
    memcpy(out, p->network.ssid, 33);
    memcpy(out + 33, p->network.hidden ? manual_bssid : p->network.bssid, 6);
    out[39] = p->network.hidden ? 1 : p->network.channel;
    out[40] = p->network.open;
    memcpy(out + 41, p->password, 65);
}

static bool unpack(wifi_profile_t *p, const uint8_t *in)
{
    memcpy(p->network.ssid, in, 33);
    p->network.hidden = !memcmp(in + 33, manual_bssid, 6);
    if (p->network.hidden && in[39] != 1) return false;
    if (p->network.hidden) memset(p->network.bssid, 0, 6);
    else memcpy(p->network.bssid, in + 33, 6);
    p->network.channel = p->network.hidden ? 0 : in[39];
    p->network.open = in[40] != 0;
    memcpy(p->password, in + 41, 65);
    return in[40] <= 1 && (valid(p) || !memcmp(in, (uint8_t[PROFILE]){0}, PROFILE));
}

static void gift(uint8_t *out, const wifi_saved_t *s)
{
    memcpy(out, s->key, 32);
    put(out + 32, s->revision);
    put(out + 40, s->writer);
}

static bool read_gift(wifi_saved_t *s, const uint8_t *in)
{
    memcpy(s->key, in, 32);
    s->revision = get(in + 32);
    s->writer = get(in + 40);
    return (s->revision != 0) == (s->writer != 0) && (!s->revision || trusted(s));
}

static bool random_bytes(void *ctx, uint8_t *p, size_t n)
{
    wifi_sync_t *w = ctx;
    return w->random && w->random(w->group->io.ctx, p, n);
}

static bool send_bytes(void *ctx, const uint8_t *p, size_t n)
{
    wifi_sync_t *w = ctx;
    group_io_t *io = &w->group->io;
    return io->send && io->send(io->ctx, p, n);
}

static bool store(void *ctx, const group_saved_t *next, const uint8_t *group, size_t len)
{
    wifi_sync_t *w = ctx;
    tracker_group_t *g = w->group;
    wifi_saved_t s = w->edit ? *w->edit : w->saved;
    bool leaving = !next->id && !next->joining && (g->saved.id || g->saved.joining);
    bool creating = next->id && !g->saved.id && !g->saved.joining;
    bool starting = next->joining && !g->saved.joining;
    bool ok = false;
    if (leaving || starting) {
        s = (wifi_saved_t){.local = s.local, .disabled = s.disabled};
    } else if (creating) {
        if (!random_bytes(w, s.key, sizeof(s.key)) || !trusted(&s)) goto done;
        s.pending = s.local.network.ssid[0] != 0;
    }

    uint8_t *blob = NULL;
    const uint8_t *data = group;
    if (trusted(&s) || s.local.network.ssid[0] || s.disabled) {
        blob = malloc(DISK + len);
        if (!blob) goto done;
        memcpy(blob, "MW\1", 3);
        blob[3] = s.disabled | (s.pending << 1) | (s.forgotten << 2);
        gift(blob + 4, &s);
        pack(blob + 4 + GIFT, &s.local);
        pack(blob + 4 + GIFT + PROFILE, &s.shared);
        memcpy(blob + DISK, group, len);
        data = blob;
        len += DISK;
    }
    ok = g->io.store && g->io.store(g->io.ctx, data, len);
    if (blob) {
        mbedtls_platform_zeroize(blob, len);
        free(blob);
    }
    if (ok) {
        w->saved = s;
        g->auth_tag = trusted(&s) ? settings_tag : NULL;
        g->admission_pending = next->joining && !trusted(&s);
        if (leaving || creating || starting) pair_link_reset(&w->link);
    }
done:
    mbedtls_platform_zeroize(&s, sizeof(s));
    return ok;
}

static bool save(wifi_sync_t *w, wifi_saved_t *s)
{
    w->edit = s;
    bool ok = group_checkpoint(w->group);
    w->edit = NULL;
    mbedtls_platform_zeroize(s, sizeof(*s));
    if (ok) w->group->private_due = true;
    return ok;
}

static bool adopt(void *ctx, const uint8_t *in)
{
    wifi_sync_t *w = ctx;
    if (!w->group->admission_pending) return false;
    wifi_saved_t s = w->saved;
    if (!read_gift(&s, in) || !trusted(&s)) {
        mbedtls_platform_zeroize(&s, sizeof(s));
        return false;
    }
    bool ok = save(w, &s);
    if (ok) w->group->due = true;
    return ok;
}

bool wifi_decide(wifi_sync_t *w, uint32_t generation, const char *digits)
{
    if (!trusted(&w->saved) || !w->group->saved.id ||
        (digits && group_peer_count(w->group) >= GROUP_PEERS)) return false;
    uint8_t material[GIFT];
    gift(material, &w->saved);
    bool ok = pair_link_decide(&w->link, generation, digits, material);
    mbedtls_platform_zeroize(material, sizeof(material));
    return ok;
}

// Group members relay the winning profile, including its original revision.
// Authenticate the envelope (group, actual transmitter, format) as AAD.
// Independent 96-bit hardware-random IVs need no reboot-sensitive counter.
static void publish(wifi_sync_t *w)
{
    const wifi_saved_t *s = &w->saved;
    if (!s->shared.network.ssid[0]) return;
    uint8_t frame[FRAME] = {'M','W',1,1}, plain[BODY];
    put(frame + 4, w->group->saved.id);
    put(frame + 12, w->group->device);
    if (!random_bytes(w, frame + HEADER, NONCE)) return;
    put(plain, s->revision);
    put(plain + 8, s->writer);
    pack(plain + 16, &s->shared);
    mbedtls_gcm_context c;
    mbedtls_gcm_init(&c);
    if (!mbedtls_gcm_setkey(&c, MBEDTLS_CIPHER_ID_AES, s->key, 256) &&
        !mbedtls_gcm_crypt_and_tag(&c, MBEDTLS_GCM_ENCRYPT, BODY, frame + HEADER, NONCE,
                                  frame, HEADER, plain, frame + HEADER + NONCE,
                                  TAG, frame + FRAME - TAG))
        send_bytes(w, frame, FRAME);
    mbedtls_gcm_free(&c);
    mbedtls_platform_zeroize(plain, sizeof(plain));
}

uint64_t wifi_relative_origin(const tracker_group_t *g)
{
    uint64_t origin = PREF_TIME_RELATIVE;
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        uint64_t prior = g->saved.prefs[i].order_ms;
        if (prior >= origin && prior < PREF_TIME_UTC) origin = prior + 4;
    }
    return origin;
}

// MC v1, kind, group, target (zero for request), random challenge, [time,
// original expiry], tag. The transport source is covered by the tag too.
enum { CLOCK_REQUEST = 32, CLOCK_REPLY = 48, MAX_RTT_MS = 1500 };
_Static_assert(CLOCK_REPLY + TAG <= GROUP_FRAME_MAX, "clock reply bound");

static void clock_tick(wifi_sync_t *w, uint32_t now, bool busy)
{
    wifi_clock_t *c = &w->clock;
    tracker_group_t *g = w->group;
    if (!c->read || !c->sample) return;
    if (c->now) now = c->now(c->ctx);
    unsigned peers = group_peer_count(g);
    if (c->group != g->saved.id || c->peers != peers) {
        c->group = g->saved.id;
        c->peers = peers;
        c->outstanding = false;
        c->delay = 0;
    }
    if (now - c->sent > MAX_RTT_MS) c->outstanding = false;
    if (busy || !peers || now - c->sent < c->delay) return;
    uint64_t until;
    bool calibrated = c->read(c->ctx, c->group, &until) != 0;
    c->sent = now;
    c->delay = calibrated ? 3600000 : c->delay == 0 ? 3000 : 60000;
    c->outstanding = false;
    uint8_t frame[CLOCK_REQUEST + TAG] = {'M','C',1,1};
    put(frame + 4, c->group);
    if (!random_bytes(w, c->challenge, sizeof(c->challenge))) return;
    memcpy(frame + 20, c->challenge, sizeof(c->challenge));
    c->outstanding = wifi_auth_tag(w, g->device, frame, CLOCK_REQUEST, frame + CLOCK_REQUEST) &&
                     send_bytes(w, frame, sizeof(frame));
}

static void receive_clock(wifi_sync_t *w, uint64_t from, const uint8_t *p, size_t len)
{
    wifi_clock_t *c = &w->clock;
    tracker_group_t *g = w->group;
    uint8_t tag[TAG];
    if (!c->read || !c->sample || !trusted(&w->saved) || !g->saved.id ||
        (len != CLOCK_REQUEST + TAG && len != CLOCK_REPLY + TAG) ||
        p[2] != 1 || get(p + 4) != g->saved.id ||
        !wifi_auth_tag(w, from, p, len - TAG, tag) ||
        mbedtls_ct_memcmp(tag, p + len - TAG, TAG)) return;
    if (p[3] == 1 && len == CLOCK_REQUEST + TAG && !get(p + 12)) {
        uint64_t until, time = c->read(c->ctx, g->saved.id, &until);
        uint8_t frame[CLOCK_REPLY + TAG];
        memcpy(frame, p, CLOCK_REQUEST);
        // Kind 3 offers a floor only. Receiving a request cannot establish
        // time. The requester must first prove freshness with its challenge.
        frame[3] = time ? 2 : 3;
        if (!time) {
            time = wifi_relative_origin(g);
            until = PREF_TIME_UTC;
        }
        put(frame + 12, from);
        put(frame + 32, time);
        put(frame + 40, until);
        if (wifi_auth_tag(w, g->device, frame, CLOCK_REPLY, frame + CLOCK_REPLY))
            send_bytes(w, frame, sizeof(frame));
    } else if ((p[3] == 2 || p[3] == 3) && len == CLOCK_REPLY + TAG && c->outstanding &&
               c->group == g->saved.id && get(p + 12) == g->device &&
               !memcmp(p + 20, c->challenge, sizeof(c->challenge))) {
        uint32_t rtt = (c->now ? c->now(c->ctx) : g->now) - c->sent;
        uint64_t time = get(p + 32), until = get(p + 40), local_until;
        if (rtt > MAX_RTT_MS || time > UINT64_MAX - rtt / 2) return;
        uint64_t local = c->read(c->ctx, c->group, &local_until);
        if (p[3] == 3) {
            if (local || until != PREF_TIME_UTC || time < PREF_TIME_RELATIVE || time >= until) return;
            uint64_t origin = wifi_relative_origin(g);
            if (time < origin) time = origin;
        }
        // With equally fresh UTC clocks follow only the lowest visible ID.
        // Relative clocks can have restarted in isolated parts of a table.
        // They move forward together once a live exchange is possible.
        if (local >= PREF_TIME_UTC && until == local_until) {
            if (from >= g->device) return;
            for (unsigned i = 0; i < GROUP_PEERS; ++i)
                if (g->peers[i].id && !g->peers[i].reserved && g->peers[i].id < from) return;
        }
        c->sample(c->ctx, c->group, time + rtt / 2, until);
    }
}

static void receive(void *ctx, uint64_t from, const uint8_t *p, size_t len)
{
    wifi_sync_t *w = ctx;
    if (p[1] == 'C') {
        receive_clock(w, from, p, len);
        return;
    }
    if (p[1] == 'J') {
        pair_link_receive(&w->link, from, p, len);
        return;
    }
    const wifi_saved_t *old = &w->saved;
    if (!trusted(old) || !w->group->saved.id || len != FRAME || memcmp(p, "MW\1\1", 4) ||
        get(p + 4) != w->group->saved.id || get(p + 12) != from) return;
    uint8_t plain[BODY];
    mbedtls_gcm_context c;
    mbedtls_gcm_init(&c);
    bool ok = !mbedtls_gcm_setkey(&c, MBEDTLS_CIPHER_ID_AES, old->key, 256) &&
        !mbedtls_gcm_auth_decrypt(&c, BODY, p + HEADER, NONCE, p, HEADER, p + FRAME - TAG,
                                  TAG, p + HEADER + NONCE, plain);
    mbedtls_gcm_free(&c);
    if (ok) {
        uint64_t rev = get(plain), writer = get(plain + 8);
        // Joining peers receive a revision before its profile. A deliberate
        // local erase also leaves the profile blank but must survive relays.
        bool missing = !old->forgotten && !old->shared.network.ssid[0];
        bool newer = rev > old->revision || (rev == old->revision &&
            (writer > old->writer || (writer == old->writer && missing)));
        if (rev && writer && newer) {
            wifi_saved_t s = *old;
            s.revision = rev;
            s.writer = writer;
            s.forgotten = false;
            s.pending = false;
            if (unpack(&s.shared, plain + 16) && valid(&s.shared)) save(w, &s);
            else mbedtls_platform_zeroize(&s, sizeof(s));
        }
    }
    mbedtls_platform_zeroize(plain, sizeof(plain));
}

void wifi_sync_reset(wifi_sync_t *w)
{
    pair_link_reset(&w->link);
    uint32_t generation = w->link.status.generation;
    mbedtls_platform_zeroize(w, sizeof(*w));
    w->link.status.generation = generation;
}

bool wifi_sync_init(wifi_sync_t *w, tracker_group_t *g, uint64_t device, group_io_t io,
                    bool (*random)(void *, uint8_t *, size_t),
                    const uint8_t *legacy, const uint8_t *blob, size_t len)
{
    wifi_sync_reset(w);
    w->group = g;
    w->random = random;
    wifi_saved_t *s = &w->saved;
    if (blob && len >= 2 && !memcmp(blob, "MW", 2)) {
        if (len <= DISK || len > WIFI_STORE_MAX || blob[2] != 1 || blob[3] > 7 ||
            !read_gift(s, blob + 4) || !unpack(&s->local, blob + 4 + GIFT) ||
            !unpack(&s->shared, blob + 4 + GIFT + PROFILE)) goto invalid;
        s->disabled = blob[3] & 1;
        s->pending = blob[3] & 2;
        s->forgotten = blob[3] & 4;
        blob += DISK;
        len -= DISK;
    }
    if (!group_init(g, device, io, legacy, blob, len) ||
        (trusted(s) && (!g->saved.id && !g->saved.joining)) ||
        (s->shared.network.ssid[0] && !s->revision) ||
        (s->forgotten && (!s->revision || s->shared.network.ssid[0])) ||
        (s->pending && (!trusted(s) || !s->local.network.ssid[0]))) goto invalid;
    g->private_ctx = w;
    g->auth_tag = trusted(s) ? settings_tag : NULL;
    g->private_store = store;
    g->private_receive = receive;
    g->admission_pending = g->saved.joining && !trusted(s);
    g->private_due = true;
    return true;

invalid:
    mbedtls_platform_zeroize(s, sizeof(*s));
    group_init(g, device, io, legacy, NULL, 0);
    g->storage_error = true;
    return false;
}

const wifi_profile_t *wifi_selected(const wifi_sync_t *w)
{
    const wifi_saved_t *s = &w->saved;
    if (w->group->saved.joining) return NULL;
    const wifi_profile_t *p = trusted(s) && !s->pending ? &s->shared : &s->local;
    return p->network.ssid[0] ? p : NULL;
}

bool wifi_edit(wifi_sync_t *w, const wifi_network_t *network, const char *password)
{
    if (!network || !password || strlen(password) > 64 || w->group->saved.joining) return false;
    wifi_saved_t s = w->saved;
    s.local = (wifi_profile_t){.network = *network};
    strcpy(s.local.password, password);
    if (!valid(&s.local)) {
        mbedtls_platform_zeroize(&s, sizeof(s));
        return false;
    }
    s.pending = trusted(&s);
    s.disabled = false;
    return save(w, &s);
}

bool wifi_forget_networks(wifi_sync_t *w)
{
    if (w->group->saved.joining) return false;
    wifi_saved_t s = w->saved;
    s.local = s.shared = (wifi_profile_t){0};
    s.pending = false;
    s.forgotten = s.revision != 0;
    return save(w, &s);
}

bool wifi_enable(wifi_sync_t *w, bool enable)
{
    if (enable == !w->saved.disabled) return true;
    wifi_saved_t s = w->saved;
    s.disabled = !enable;
    return save(w, &s);
}

void wifi_sync_tick(wifi_sync_t *w, uint32_t now, bool online, bool busy)
{
    tracker_group_t *g = w->group;
    pair_link_t *p = &w->link;
    pair_io_t io = {.ctx=w, .random=random_bytes, .send=send_bytes, .adopt=adopt};
    if (g->admission_pending && !p->group && p->status.state == PAIR_NONE)
        pair_link_join(p, io, g->device, g->saved.joining, now);
    if (g->saved.id && trusted(&w->saved) && !p->host)
        pair_link_host(p, io, g->device, g->saved.id);
    if (g->saved.id && !trusted(&w->saved) && p->status.state != PAIR_LEGACY) {
        p->status.state = PAIR_LEGACY;
        ++p->status.generation;
    }
    // Transfers have already run. Service expiry even when a player leaves
    // an offer open, so a displayed one-time code cannot outlive its window.
    pair_link_tick(p, now);
    if (!g->saved.id || !trusted(&w->saved)) return;
    clock_tick(w, now, busy);
    if (!busy && online && w->saved.pending && !w->saved.disabled && w->saved.revision != UINT64_MAX &&
        (!w->retry_save || now - w->last_save >= 3000)) {
        wifi_saved_t s = w->saved;
        s.shared = s.local;
        s.forgotten = false;
        s.pending = false;
        s.revision++;
        s.writer = g->device;
        w->last_save = now;
        w->retry_save = !save(w, &s);
        if (!w->retry_save) g->private_changed = true;
    }
    if (g->private_due || now - w->last_tx >= 1500u + g->device % 501u) {
        g->private_due = false;
        w->last_tx = now;
        publish(w);
    }
}
