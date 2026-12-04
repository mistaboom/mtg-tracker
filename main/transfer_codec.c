#include "transfer_codec.h"
#include <string.h>

_Static_assert(2 + 6 * 8 + 2 + 4 + TRACKER_NAME_SIZE <= GROUP_MESSAGE_MAX, "Offer frame");
_Static_assert(101 + TRACKER_NAME_SIZE + TRACKER_MARKERS * (TRACKER_NAME_SIZE + 3)
               + COUNTER_TYPES * (TRACKER_NAME_SIZE + 4) <= TRANSFER_STORE_MAX, "Game record");

typedef struct { uint8_t *p; size_t n; } writer_t;
typedef struct { const uint8_t *p; size_t n; bool bad; } reader_t;

// Writers have fixed worst-case bounds above. Readers check every field.
static void put(writer_t *w, uint64_t value, unsigned bytes)
{
    while (bytes--) {
        w->p[w->n++] = (uint8_t)value;
        value >>= 8;
    }
}

static uint64_t get(reader_t *r, unsigned bytes)
{
    if (r->n < bytes) {
        r->bad = true;
        return 0;
    }
    uint64_t value = 0;
    for (unsigned i = 0; i < bytes; ++i) value |= (uint64_t)*r->p++ << (8 * i);
    r->n -= bytes;
    return value;
}

static void name_out(writer_t *w, const char *name)
{
    size_t n = strlen(name);
    put(w, n, 1);
    memcpy(w->p + w->n, name, n);
    w->n += n;
}

static void name_in(reader_t *r, char *name)
{
    size_t n = get(r, 1);
    if (n >= TRACKER_NAME_SIZE || n > r->n || memchr(r->p, 0, n)) {
        r->bad = true;
        return;
    }
    memcpy(name, r->p, n);
    name[n] = 0;
    r->p += n;
    r->n -= n;
}

static void key_out(writer_t *w, const transfer_key_t *k)
{
    put(w, k->sender, 8);
    put(w, k->id, 8);
    put(w, k->source_object, 8);
    put(w, k->recipient, 8);
    put(w, k->claim, 8);
    put(w, k->destination_object, 8);
}

static void key_in(reader_t *r, transfer_key_t *k)
{
    k->sender = get(r, 8);
    k->id = get(r, 8);
    k->source_object = get(r, 8);
    k->recipient = get(r, 8);
    k->claim = get(r, 8);
    k->destination_object = get(r, 8);
}

static void item_out(writer_t *w, const counter_item_t *item)
{
    name_out(w, item->name);
    put(w, item->amount, 4);
}

static void item_in(reader_t *r, counter_item_t *item)
{
    name_in(r, item->name);
    item->amount = get(r, 4);
}

size_t transfer_pack(uint8_t out[GROUP_MESSAGE_MAX], const transfer_packet_t *p)
{
    writer_t w = {out, 0};
    put(&w, 1, 1);
    put(&w, p->kind, 1);
    key_out(&w, &p->key);
    if (p->kind == TX_OFFER) {
        put(&w, p->count, 1);
        put(&w, p->index, 1);
        item_out(&w, &p->item);
    }
    return w.n;
}

bool transfer_unpack(transfer_packet_t *p, const uint8_t *data, size_t len)
{
    if (!data || len > GROUP_MESSAGE_MAX) return false;
    reader_t r = {data, len, false};
    if (get(&r, 1) != 1) return false;
    p->kind = get(&r, 1);
    if (p->kind < TX_OFFER || p->kind > TX_FINISH) return false;
    transfer_key_t *k = &p->key;
    key_in(&r, k);
    if (!k->sender || !k->id || !k->source_object) return false;
    if (p->kind == TX_OFFER || p->kind == TX_WITHDRAW) {
        if (k->recipient || k->claim || k->destination_object) return false;
    } else if (!k->recipient || k->recipient == k->sender || !k->claim || !k->destination_object) {
        return false;
    }
    if (p->kind == TX_OFFER) {
        p->count = get(&r, 1);
        p->index = get(&r, 1);
        item_in(&r, &p->item);
        if (p->count > COUNTER_TYPES || p->index >= p->count || !p->item.amount ||
            r.bad || !tracker_valid_name(p->item.name)) return false;
    }
    return !r.bad && !r.n;
}

// The store also protects against a damaged or accidentally truncated record.
// FNV-1a is an integrity check, not authentication.
static uint32_t checksum(const uint8_t *data, size_t len)
{
    uint32_t hash = 2166136261u;
    while (len--) hash = (hash ^ *data++) * 16777619u;
    return hash;
}

size_t transfer_encode(uint8_t out[TRANSFER_STORE_MAX], const transfer_saved_t *s)
{
    writer_t w = {out, 0};
    put(&w, 1, 1);
    put(&w, s->serial, 8);
    put(&w, s->object, 8);
    put(&w, s->group, 8);
    put(&w, s->phase, 1);
    key_out(&w, &s->key);
    const tracker_record_t *m = &s->model.active;
    put(&w, m->mode, 1);
    name_out(&w, m->name);
    put(&w, m->quantity, 4);
    put(&w, m->base_power, 4);
    put(&w, m->base_toughness, 4);
    put(&w, m->power_modifier, 4);
    put(&w, m->toughness_modifier, 4);
    put(&w, m->used, 1);
    for (unsigned i = 0; i < m->used; ++i) {
        const tracker_marker_t *a = &m->markers[i];
        name_out(&w, a->name);
        put(&w, a->kind, 1);
        put(&w, a->amount, 2);
    }
    put(&w, s->selection.used, 1);
    for (unsigned i = 0; i < s->selection.used; ++i) item_out(&w, &s->selection.items[i]);
    put(&w, checksum(out, w.n), 4);
    return w.n;
}

bool transfer_decode(transfer_saved_t *s, const uint8_t *data, size_t len)
{
    if (!data || len < 4 || len > TRANSFER_STORE_MAX) return false;
    reader_t tail = {data + len - 4, 4, false};
    if (get(&tail, 4) != checksum(data, len - 4)) return false;
    reader_t r = {data, len - 4, false};
    if (get(&r, 1) != 1) return false;
    memset(s, 0, sizeof(*s));
    s->serial = get(&r, 8);
    s->object = get(&r, 8);
    s->group = get(&r, 8);
    s->phase = get(&r, 1);
    key_in(&r, &s->key);
    tracker_record_t *m = &s->model.active;
    m->mode = get(&r, 1);
    name_in(&r, m->name);
    m->quantity = (int32_t)get(&r, 4);
    m->base_power = (int32_t)get(&r, 4);
    m->base_toughness = (int32_t)get(&r, 4);
    m->power_modifier = (int32_t)get(&r, 4);
    m->toughness_modifier = (int32_t)get(&r, 4);
    m->used = get(&r, 1);
    if (m->used > TRACKER_MARKERS) return false;
    for (unsigned i = 0; i < m->used; ++i) {
        tracker_marker_t *a = &m->markers[i];
        name_in(&r, a->name);
        a->kind = get(&r, 1);
        a->amount = get(&r, 2);
    }
    s->selection.used = get(&r, 1);
    if (s->selection.used > COUNTER_TYPES) return false;
    for (unsigned i = 0; i < s->selection.used; ++i) item_in(&r, &s->selection.items[i]);
    return !r.bad && !r.n && tracker_valid(m) && s->object && s->object <= s->serial &&
           s->phase <= TRANSFER_DECLINED &&
           (s->phase == TRANSFER_IDLE ? !s->selection.used : counter_selection_valid(&s->selection));
}
