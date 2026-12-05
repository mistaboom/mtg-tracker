#include "quick_history.h"
#include "device_settings.h"
#include "device_power.h"
#include "keyboard.h"
#include "nvs.h"
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

// Stable across vocabulary reorderings. Only ability names use these IDs.
// Check uniqueness against the whole catalog in the host suite. Storing the
// full tracker name keeps even twelve abilities within one paired frame.
static uint32_t ability_id(const char *name)
{
    uint32_t h = 2166136261u;
    while (*name) h = (h ^ (uint8_t)*name++) * 16777619u;
    return h;
}

static const vocabulary_t *ability(uint32_t id)
{
    // Heartbeats and menu redraws repeatedly decode the same few names.
    // A cache collision only costs a catalog scan. Verify every hit.
    static const vocabulary_t *recent[64];
    const vocabulary_t **slot = &recent[id % (sizeof(recent) / sizeof(*recent))];
    if (*slot && ability_id((*slot)->name) == id) return *slot;
    for (size_t i = 0; i < vocabulary_count; ++i) {
        if (ability_id(vocabulary[i].name) != id) continue;
        *slot = vocabulary + i;
        return *slot;
    }
    return NULL;
}

static void put(uint8_t *p, uint64_t v, unsigned n)
{
    while (n--) { *p++ = v; v >>= 8; }
}

static uint64_t get(const uint8_t *p, unsigned n)
{
    uint64_t v = 0;
    while (n) v = (v << 8) | p[--n];
    return v;
}

static int compare_marker(const void *a, const void *b) { return memcmp(a, b, 7); }

bool quick_capture(quick_preset_t *out, const tracker_record_t *r)
{
    out->size = 0;
    if (r->mode == TRACK_UNNAMED || !tracker_valid(r)) return false;
    uint8_t *p = out->data;
    size_t n = strlen(r->name);
    p[0] = r->mode;
    p[1] = n;
    memcpy(p + 2, r->name, n);
    put(p + 2 + n, (uint32_t)r->base_power, 4);
    put(p + 6 + n, (uint32_t)r->base_toughness, 4);
    uint8_t *first = p + 10 + n, *end = first;
    for (unsigned i = 0; i < r->used; ++i) {
        const tracker_marker_t *m = &r->markers[i];
        if (m->kind == MARK_COUNTER) continue;
        put(end, ability_id(m->name), 4);
        end[4] = m->kind;
        put(end + 5, m->amount, 2);
        end += 7;
    }
    qsort(first, (end - first) / 7, 7, compare_marker);
    out->size = end - p;
    return true;
}

bool quick_restore(tracker_record_t *out, const quick_preset_t *preset)
{
    const uint8_t *p = preset->data;
    if (preset->size < 11 || preset->size > QUICK_SIZE) return false;
    unsigned n = p[1];
    if (!n || n >= TRACKER_NAME_SIZE || 10 + n > preset->size || memchr(p + 2, 0, n) ||
        (preset->size - 10 - n) % 7 || (p[0] != TRACK_CREATURE && p[0] != TRACK_NONCREATURE)) return false;
    memset(out, 0, sizeof(*out));
    out->mode = p[0];
    out->quantity = 1;
    memcpy(out->name, p + 2, n);
    out->base_power = (int32_t)get(p + 2 + n, 4);
    out->base_toughness = (int32_t)get(p + 6 + n, 4);
    for (unsigned i = 10 + n; i < preset->size; i += 7) {
        const uint8_t *m = p + i;
        const vocabulary_t *v = ability(get(m, 4));
        if (!v || !(v->actions & (VOC_ABILITY | VOC_CREATURE_ABILITY)) ||
            (m[4] != MARK_ABILITY && m[4] != MARK_NUMBERED_ABILITY) ||
            (out->used && compare_marker(m - 7, m) > 0) || out->used >= TRACKER_MARKERS ||
            (m[4] == MARK_ABILITY && tracker_find_marker(out, v->name, MARK_ABILITY) >= 0)) return false;
        tracker_marker_t *a = &out->markers[out->used++];
        strcpy(a->name, v->name);
        a->kind = m[4];
        a->amount = get(m + 5, 2);
    }
    return tracker_valid(out);
}

static bool equal(const quick_preset_t *a, const quick_preset_t *b)
{
    return a->size == b->size && !memcmp(a->data, b->data, a->size);
}

// Keep a deterministic newest-first order even for simultaneous edits on
// separate boards. A clear advances the generation, including on an empty list.
typedef struct {
    uint64_t order, writer;
    quick_preset_t preset;
} entry_t;

typedef struct {
    uint64_t group, epoch;
    unsigned count;
    entry_t rows[QUICK_LIMIT];
} history_t;

static EXT_RAM_BSS_ATTR history_t history, draft;
static EXT_RAM_BSS_ATTR tracker_record_t check;
static bool ready;
typedef struct {
    uint64_t id;
    uint32_t seen, sample;
    quick_preset_t preset;
} live_t;
static EXT_RAM_BSS_ATTR struct {
    live_t peers[GROUP_PEERS];
    uint32_t membership, last_live, last_entry, last_check;
    unsigned cursor;
    bool sent, connected;
    quick_preset_t active;
} sync_state;
static const char key[] = "recents_v1";
enum { STORE_MAX = 18 + QUICK_LIMIT * (17 + QUICK_SIZE) };
static EXT_RAM_BSS_ATTR uint8_t blob[STORE_MAX];

static bool newer(const entry_t *a, const entry_t *b)
{
    return a->order > b->order || (a->order == b->order && a->writer > b->writer);
}

static bool merge(history_t *h, const entry_t *e)
{
    unsigned i = 0;
    while (i < h->count && !equal(&h->rows[i].preset, &e->preset)) ++i;
    if (i < h->count && !newer(e, &h->rows[i])) return false;
    if (i == QUICK_LIMIT) {
        --i;
        if (!newer(e, &h->rows[i])) return false;
    } else if (i == h->count) ++h->count;
    while (i && newer(e, &h->rows[i - 1])) {
        h->rows[i] = h->rows[i - 1];
        --i;
    }
    h->rows[i] = *e;
    return true;
}

static size_t encode_entry(uint8_t *p, const entry_t *e)
{
    put(p, e->order, 8);
    put(p + 8, e->writer, 8);
    p[16] = e->preset.size;
    memcpy(p + 17, e->preset.data, e->preset.size);
    return 17 + e->preset.size;
}

static bool decode_entry(entry_t *e, const uint8_t *p, size_t n)
{
    if (n < 17 || p[16] > QUICK_SIZE || 17u + p[16] > n) return false;
    e->order = get(p, 8);
    e->writer = get(p + 8, 8);
    e->preset.size = p[16];
    memcpy(e->preset.data, p + 17, e->preset.size);
    return e->order && e->order != UINT64_MAX && quick_restore(&check, &e->preset);
}

static bool save(void)
{
    blob[0] = 1;
    put(blob + 1, draft.epoch, 8);
    put(blob + 9, draft.group, 8);
    blob[17] = draft.count;
    size_t n = 18;
    for (unsigned i = 0; i < draft.count; ++i) n += encode_entry(blob + n, &draft.rows[i]);
    nvs_handle_t h;
    if (nvs_open("mtg_settings", NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_blob(h, key, blob, n);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) return false;
    history = draft;
    ready = true;
    return true;
}

void quick_history_load(void)
{
    memset(&sync_state, 0, sizeof(sync_state));
    memset(&history, 0, sizeof(history));
    size_t n = sizeof(blob);
    nvs_handle_t h;
    esp_err_t err = nvs_open("mtg_settings", NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_blob(h, key, blob, &n);
        nvs_close(h);
    }
    ready = err == ESP_ERR_NVS_NOT_FOUND;
    if (err != ESP_OK || n < 18 || blob[0] != 1 || blob[17] > QUICK_LIMIT) return;
    draft = history;
    draft.epoch = get(blob + 1, 8);
    draft.group = get(blob + 9, 8);
    size_t pos = 18;
    for (unsigned i = 0; i < blob[17]; ++i) {
        entry_t e = {0};
        if (!decode_entry(&e, blob + pos, n - pos) || !merge(&draft, &e)) return;
        pos += 17 + e.preset.size;
    }
    if (pos != n) return;
    history = draft;
    ready = true;
}

bool quick_history_clear(void)
{
    memset(&draft, 0, sizeof(draft));
    draft.group = device_group()->saved.id;
    draft.epoch = (draft.group == history.group ? history.epoch : 0) + 1;
    return save();
}

static bool remember(const tracker_record_t *r, bool existing_only)
{
    entry_t e = {.order = draft.count ? draft.rows[0].order + 1 : 1, .writer = device_group()->device};
    if (!r || !quick_capture(&e.preset, r)) return false;
    if (existing_only) {
        unsigned i = 0;
        while (i < history.count && !equal(&history.rows[i].preset, &e.preset)) ++i;
        if (i == history.count) return false;
    }
    return merge(&draft, &e);
}

bool quick_history_remember(const tracker_record_t *outgoing, const tracker_record_t *selected)
{
    if (!ready) quick_history_load();
    if (!ready) return false;
    draft = history;
    if (!draft.count && !draft.epoch) draft.group = device_group()->saved.id;
    bool changed = remember(outgoing, false);
    if (remember(selected, true)) changed = true;
    return !changed || save();
}

// Group membership and live suggestions are independent of durable history.
// A heartbeat repairs lost changes. Only active suggestions expire; there is
// no dwell timer and a vanished peer never creates a history entry.
enum { LIVE = 1, RECENT = 2, HEADER = 10, LIVE_MS = 2000, EXPIRE_MS = 7500 };
_Static_assert(HEADER + 17 + QUICK_SIZE <= GROUP_MESSAGE_MAX - GROUP_TAG_SIZE, "paired preset fits");

static bool connected(void)
{
    const tracker_group_t *g = device_group();
    bool online = ready && g->saved.id && g->auth_tag && device_wireless_enabled();
    if (sync_state.membership != g->membership || sync_state.connected != online) {
        memset(&sync_state, 0, sizeof(sync_state));
        sync_state.membership = g->membership;
        sync_state.connected = online;
    }
    return online;
}

static uint64_t epoch(void)
{
    return history.group == device_group()->saved.id ? history.epoch : 0;
}

static bool heard(uint64_t id)
{
    const tracker_group_t *g = device_group();
    for (unsigned i = 0; i < GROUP_PEERS; ++i)
        if (g->peers[i].id == id && !g->peers[i].reserved) return true;
    return false;
}

void quick_history_receive(uint64_t source, const uint8_t *p, size_t n)
{
    if (!connected() || !heard(source) || n < HEADER || p[0] != 1) return;
    uint64_t incoming = get(p + 2, 8);
    if (incoming < epoch() || incoming == UINT64_MAX) return;
    entry_t e = {0};
    size_t size = n - HEADER;
    if (p[1] == LIVE) {
        if (size < 4 || size > QUICK_SIZE + 4) return;
        e.preset.size = size - 4;
        memcpy(e.preset.data, p + HEADER + 4, e.preset.size);
        if (e.preset.size && !quick_restore(&check, &e.preset)) return;
    } else if (p[1] != RECENT || !decode_entry(&e, p + HEADER, size) ||
               size != 17u + e.preset.size || !e.writer) return;

    // Only an explicit clear advances the epoch. Delayed or offline peers
    // cannot reintroduce entries from before it. Scope clears to this group.
    uint64_t group = device_group()->saved.id;
    bool advanced = incoming > epoch();
    // A new member brings its own shortcuts. Adopt the table's current
    // generation without applying a clear from before those rows joined it.
    bool adopting = history.group != group && history.count;
    if (advanced || adopting || p[1] == RECENT) {
        draft = history;
        if (advanced && !adopting) draft.count = 0;
        draft.group = group;
        draft.epoch = incoming;
        bool changed = p[1] == RECENT && merge(&draft, &e);
        if ((advanced || adopting || changed) && !save()) return;
    }
    if (p[1] != LIVE) return;
    live_t *slot = NULL;
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        live_t *peer = &sync_state.peers[i];
        if (peer->id == source) { slot = peer; break; }
        if (!slot && (!peer->id || !heard(peer->id))) slot = peer;
    }
    if (!slot) return;
    // Ignore delayed or duplicate heartbeats. After a restart the sender's
    // tick can go backwards, so accept a new baseline once the old one expires.
    uint32_t now = device_group()->now, sample = get(p + HEADER, 4);
    if (slot->id == source && now - slot->seen < EXPIRE_MS && (int32_t)(sample - slot->sample) <= 0) return;
    *slot = (live_t){source, now, sample, e.preset};
}

void quick_history_tick(uint32_t now, const tracker_record_t *active)
{
    if (!connected() || now - sync_state.last_check < 150 || !group_peer_count(device_group()) ||
        transfer_locked(device_transfers())) return;
    sync_state.last_check = now;
    uint8_t packet[GROUP_MESSAGE_MAX] = {1};
    put(packet + 2, epoch(), 8);
    quick_preset_t current = {0};
    quick_capture(&current, active);
    if (!sync_state.sent || !equal(&current, &sync_state.active) || now - sync_state.last_live >= LIVE_MS) {
        packet[1] = LIVE;
        put(packet + HEADER, now, 4);
        memcpy(packet + HEADER + 4, current.data, current.size);
        if (device_group_send(QUICK_TOPIC, packet, HEADER + 4 + current.size)) {
            sync_state.sent = true;
            sync_state.last_live = now;
            sync_state.active = current;
        }
    } else if (history.count && now - sync_state.last_entry >= 850) {
        // Repeat one row at a time, so new members converge without a burst
        // competing with settings, transfers or firmware traffic.
        packet[1] = RECENT;
        unsigned i = sync_state.cursor % history.count;
        size_t n = encode_entry(packet + HEADER, &history.rows[i]);
        if (device_group_send(QUICK_TOPIC, packet, HEADER + n)) {
            sync_state.cursor = i + 1;
            sync_state.last_entry = now;
        }
    }
}

unsigned quick_history_choices(quick_preset_t rows[QUICK_CHOICES])
{
    unsigned count = 0;
    if (connected()) {
        for (unsigned i = 0; i < GROUP_PEERS; ++i) {
            const live_t *peer = &sync_state.peers[i];
            if (!peer->preset.size || !heard(peer->id) || device_group()->now - peer->seen >= EXPIRE_MS)
                continue;
            bool duplicate = false;
            for (unsigned j = 0; j < history.count; ++j)
                duplicate |= equal(&history.rows[j].preset, &peer->preset);
            for (unsigned j = 0; j < count; ++j)
                duplicate |= equal(&rows[j], &peer->preset);
            if (!duplicate) rows[count++] = peer->preset;
        }
    }
    for (unsigned i = 0; i < history.count; ++i) rows[count++] = history.rows[i].preset;
    return count;
}
