#include "quick_history.h"
#include "device_settings.h"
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
    for (size_t i = 0; i < vocabulary_count; ++i)
        if (ability_id(vocabulary[i].name) == id) return vocabulary + i;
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
    uint64_t epoch;
    unsigned count;
    entry_t rows[QUICK_LIMIT];
} history_t;

static EXT_RAM_BSS_ATTR history_t history, draft;
static bool ready;
static const char key[] = "recents_v1";
enum { STORE_MAX = 10 + QUICK_LIMIT * (17 + QUICK_SIZE) };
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
    static EXT_RAM_BSS_ATTR tracker_record_t check;
    return e->order && e->order != UINT64_MAX && quick_restore(&check, &e->preset);
}

static bool save(void)
{
    blob[0] = 1;
    put(blob + 1, draft.epoch, 8);
    blob[9] = draft.count;
    size_t n = 10;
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
    memset(&history, 0, sizeof(history));
    size_t n = sizeof(blob);
    nvs_handle_t h;
    esp_err_t err = nvs_open("mtg_settings", NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_blob(h, key, blob, &n);
        nvs_close(h);
    }
    ready = err == ESP_ERR_NVS_NOT_FOUND;
    if (err != ESP_OK || n < 10 || blob[0] != 1 || blob[9] > QUICK_LIMIT) return;
    draft = history;
    draft.epoch = get(blob + 1, 8);
    size_t pos = 10;
    for (unsigned i = 0; i < blob[9]; ++i) {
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
    draft.epoch = history.epoch + 1;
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
    bool changed = remember(outgoing, false);
    if (remember(selected, true)) changed = true;
    return !changed || save();
}

unsigned quick_history_choices(quick_preset_t rows[QUICK_CHOICES])
{
    for (unsigned i = 0; i < history.count; ++i) rows[i] = history.rows[i].preset;
    return history.count;
}
