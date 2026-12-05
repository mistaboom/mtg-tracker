#include "counter_transfer.h"
#include "transfer_codec.h"
#include <string.h>

// A single outstanding operation per tracker keeps reservations exclusive.
// OFFERING and CLAIMING pin the current object and its capacity. Only the
// sender can transition OFFERING to CANCELLED or ACCEPTED. Once accepted,
// neither end times out or rolls back. Every reply follows its durable write.
enum { RETRY_MS = 650, PART_MS = 100, EXPIRE_MS = 9000 };
_Static_assert(COUNTER_TYPES <= 16, "Offer fragment bitmap");

bool transfer_same_offer(const transfer_key_t *a, const transfer_key_t *b)
{
    return a->sender == b->sender && a->id == b->id && a->source_object == b->source_object;
}

bool transfer_same_key(const transfer_key_t *a, const transfer_key_t *b)
{
    return transfer_same_offer(a, b) && a->recipient == b->recipient && a->claim == b->claim &&
           a->destination_object == b->destination_object;
}

bool transfer_locked(const transfer_t *t)
{
    if (!t) return false;
    transfer_phase_t p = t->saved.phase;
    return p == TRANSFER_OFFERING || p == TRANSFER_CLAIMING ||
           p == TRANSFER_ACCEPTED || p == TRANSFER_CREDITED;
}

bool transfer_needs_radio(transfer_t *t, uint32_t now)
{
    bool pending = transfer_locked(t) || (t->withdrawals && t->saved.group &&
                                         t->saved.group == t->group->saved.id);
    for (unsigned i = 0; i < GROUP_PEERS; ++i) pending |= t->offers[i].ready;
    // An unlocked sender can still owe the final response. Allow three
    // retries, restarting the quiet period whenever another receipt arrives.
    if (pending) {
        t->settling = true;
        t->last_radio_work = now;
    }
    if (now - t->last_radio_work >= 3 * RETRY_MS + PART_MS) t->settling = false;
    return t->settling;
}

static void clear_offers(transfer_t *t)
{
    memset(t->offers, 0, sizeof(t->offers));
    ++t->generation;
}

bool transfer_has_group(const transfer_t *t)
{
    return t && t->group->saved.id && t->group->device;
}

static bool connected(transfer_t *t)
{
    uint64_t group = t->group->saved.id;
    if (group != t->observed_group) {
        clear_offers(t);
        t->observed_group = group;
    }
    return !t->uncertain && transfer_has_group(t) && (!transfer_locked(t) || group == t->saved.group);
}

static bool current(const transfer_t *t)
{
    // Compare gameplay fields only. Structure padding and unused marker slots
    // need not survive a struct assignment or a compact flash round trip.
    const tracker_record_t *a = &t->model->active, *b = &t->saved.model.active;
    if (a->mode != b->mode || a->quantity != b->quantity || a->used != b->used ||
        a->base_power != b->base_power || a->base_toughness != b->base_toughness ||
        a->power_modifier != b->power_modifier || a->toughness_modifier != b->toughness_modifier ||
        strncmp(a->name, b->name, TRACKER_NAME_SIZE)) return false;
    for (unsigned i = 0; i < a->used; ++i) {
        const tracker_marker_t *x = &a->markers[i], *y = &b->markers[i];
        if (x->kind != y->kind || x->amount != y->amount ||
            strncmp(x->name, y->name, TRACKER_NAME_SIZE)) return false;
    }
    return true;
}

static bool restored(const transfer_t *t)
{
    const transfer_saved_t *s = &t->saved;
    const transfer_key_t *k = &s->key;
    if (s->phase == TRANSFER_IDLE) return true;
    if (!s->group || !k->id || !k->source_object || !k->sender) return false;
    if (s->phase == TRANSFER_OFFERING || s->phase == TRANSFER_CANCELLED)
        return k->sender == t->group->device && k->source_object == s->object &&
               k->id == s->serial && !k->recipient && !k->claim && !k->destination_object;
    if (!k->recipient || !k->claim || !k->destination_object || k->recipient == k->sender) return false;
    if (s->phase == TRANSFER_ACCEPTED || s->phase == TRANSFER_SENT)
        return k->sender == t->group->device && k->source_object == s->object && k->id == s->serial;
    return k->recipient == t->group->device && k->destination_object == s->object && k->claim == s->serial;
}

bool transfer_init(transfer_t *t, tracker_group_t *group, tracker_state_t *model,
                   uint64_t seed, bool (*store)(void *, const uint8_t *, size_t),
                   void *ctx, const uint8_t *blob, size_t len)
{
    if (!t || !group || !model || !store || !seed) return false;
    memset(t, 0, sizeof(*t));
    t->group = group;
    t->observed_group = group->saved.id;
    t->model = model;
    t->store = store;
    t->ctx = ctx;
    t->nonce = seed;
    if (len) {
        if (!transfer_decode(&t->saved, blob, len) || !restored(t)) return false;
        *model = t->saved.model;
        t->durable = true;
    } else {
        if (!tracker_valid(&model->active)) return false;
        t->saved.model = *model;
        t->saved.serial = t->saved.object = seed;
    }
    if (t->saved.phase == TRANSFER_CANCELLED) t->withdrawals = 3;
    t->due = true;
    return true;
}

static bool commit(transfer_t *t)
{
    size_t n = transfer_encode(t->blob, &t->draft);
    if (!t->store(t->ctx, t->blob, n)) {
        if (!t->storage_error || t->uncertain) ++t->generation;
        t->storage_error = true;
        return false;
    }
    t->durable = true;
    t->storage_error = false;
    t->saved = t->draft;
    *t->model = t->saved.model;
    t->part = 0;
    t->due = true;
    ++t->generation;
    return true;
}

bool transfer_edit(transfer_t *t, bool new_object)
{
    const tracker_record_t *old = &t->saved.model.active, *next = &t->model->active;
    if (t->uncertain || transfer_locked(t) || !tracker_valid(next)) goto reject;
    new_object |= old->mode != next->mode || strcmp(old->name, next->name) != 0;
    if (!new_object && current(t)) return true;
    t->draft = t->saved;
    t->draft.model = *t->model;
    if (new_object) {
        if (t->draft.serial == UINT64_MAX) goto reject;
        t->draft.object = ++t->draft.serial;
        t->draft.phase = TRANSFER_IDLE;
        t->draft.group = 0;
        t->draft.key = (transfer_key_t){0};
        memset(&t->draft.selection, 0, sizeof(t->draft.selection));
    }
    // Preserve session-local play until this tracker first participates.
    // From that point later edits and resets must supersede the saved balance.
    if (t->durable) {
        if (!commit(t)) goto reject;
    } else {
        t->saved = t->draft;
        ++t->generation;
    }
    if (new_object) clear_offers(t);
    return true;
reject:
    *t->model = t->saved.model;
    return false;
}

static bool transmit(transfer_t *t, const transfer_packet_t *p)
{
    uint8_t frame[GROUP_MESSAGE_MAX];
    size_t len = transfer_pack(frame, p);
    return group_send(t->group, TRANSFER_TOPIC, frame, len);
}

static void reply(transfer_t *t, transfer_packet_kind_t kind, transfer_key_t key)
{
    transfer_packet_t p = {.kind = kind, .key = key};
    transmit(t, &p);
}

static transfer_result_t result(counter_result_t r)
{
    switch (r) {
    case COUNTER_OK: return TX_OK;
    case COUNTER_STACK: return TX_STACK;
    case COUNTER_FULL: return TX_FULL;
    default: return TX_INVALID;
    }
}

static void remove_offer(transfer_t *t, const transfer_key_t *k);

static transfer_result_t begin(transfer_t *t, const transfer_key_t *offer, const counter_list_t *items)
{
    if (t->uncertain) return TX_STORAGE;
    if (transfer_locked(t)) return TX_BUSY;
    if (!connected(t)) return TX_NO_GROUP;
    if (!current(t) || t->saved.serial == UINT64_MAX) return TX_INVALID;
    transfer_saved_t *s = &t->draft;
    *s = t->saved;
    counter_result_t check = offer ? counter_give(&s->model.active, items)
                                   : counter_take(&s->model.active, items);
    if (check != COUNTER_OK) return result(check);
    s->model = t->saved.model; // Reserve the selection or space, without moving it.
    s->selection = *items;
    s->group = t->observed_group;
    if (offer) {
        s->phase = TRANSFER_CLAIMING;
        s->key = *offer;
        s->key.recipient = t->group->device;
        s->key.destination_object = s->object;
        s->key.claim = ++s->serial;
    } else {
        s->phase = TRANSFER_OFFERING;
        s->key = (transfer_key_t){.sender = t->group->device, .id = ++s->serial,
                                  .source_object = s->object};
    }
    if (!commit(t)) return TX_STORAGE;
    t->queued = t->failed = t->queued_parts = 0;
    // Other senders can remain queued while this transaction is pinned.
    // Their capacity check still runs only when the player claims one.
    if (offer) remove_offer(t, &t->saved.key);
    return TX_OK;
}

transfer_result_t transfer_send(transfer_t *t, const counter_list_t *selection)
{
    if (!t || !selection) return TX_INVALID;
    return begin(t, NULL, selection);
}

const counter_list_t *transfer_offer_selection(const transfer_t *t, const transfer_key_t *key)
{
    if (!t || !key || t->observed_group != t->group->saved.id) return NULL;
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        const transfer_offer_t *o = &t->offers[i];
        if (o->ready && transfer_same_key(&o->key, key)) return &o->selection;
    }
    return NULL;
}

transfer_result_t transfer_claim(transfer_t *t, const transfer_key_t *offer)
{
    if (!t || !offer) return TX_INVALID;
    if (t->uncertain) return TX_STORAGE;
    if (transfer_locked(t)) return TX_BUSY;
    if (!connected(t)) return TX_NO_GROUP;
    const counter_list_t *items = transfer_offer_selection(t, offer);
    return items ? begin(t, offer, items) : TX_INVALID;
}

transfer_result_t transfer_cancel(transfer_t *t)
{
    if (!t) return TX_INVALID;
    if (t->uncertain) return TX_STORAGE;
    if (t->saved.phase == TRANSFER_ACCEPTED || t->saved.phase == TRANSFER_SENT) {
        t->due = true;
        return TX_ALREADY_ACCEPTED;
    }
    if (t->saved.phase == TRANSFER_CANCELLED) return TX_OK;
    if (t->saved.phase != TRANSFER_OFFERING) return TX_INVALID;
    t->draft = t->saved;
    t->draft.phase = TRANSFER_CANCELLED;
    if (!commit(t)) return TX_STORAGE;
    // Repeat the broadcast for idle observers. A claimant retries until
    // explicitly answered, even if it misses every withdrawal.
    t->withdrawals = 3;
    if (connected(t) && t->observed_group == t->saved.group)
        reply(t, TX_WITHDRAW, t->saved.key);
    return TX_OK;
}

static void remove_offer(transfer_t *t, const transfer_key_t *k)
{
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        transfer_offer_t *o = &t->offers[i];
        if (!transfer_same_offer(&o->key, k)) continue;
        memset(o, 0, sizeof(*o));
        ++t->generation;
        return;
    }
}

// A complete broadcast is only a hint. Ask the sender if it is still
// offering, binding the response to this boot, object and assembly. A delayed
// fragment cannot resurrect a withdrawn pill after reset or a lost withdrawal.
static void collect(transfer_t *t, const transfer_packet_t *p)
{
    if (transfer_same_offer(&t->saved.key, &p->key)) return;
    transfer_offer_t *o = NULL;
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        transfer_offer_t *slot = &t->offers[i];
        if (slot->key.sender == p->key.sender) { o = slot; break; }
        if (!o && !slot->key.sender) o = slot;
    }
    if (!o) return;
    if (!transfer_same_offer(&o->key, &p->key)) {
        if (o->ready) ++t->generation;
        memset(o, 0, sizeof(*o));
        o->key = p->key;
        o->selection.used = p->count;
    }
    if (o->selection.used != p->count) return;
    o->seen = t->now;
    uint16_t bit = 1u << p->index;
    if (!(o->parts & bit)) o->selection.items[p->index] = p->item;
    o->parts |= bit;
    if (o->ready || o->parts != (1u << p->count) - 1 ||
        (o->probe && t->now - o->checked < RETRY_MS) || !counter_selection_valid(&o->selection)) return;
    if (!o->probe) {
        if (!++t->nonce) ++t->nonce;
        o->probe = t->nonce;
    }
    o->checked = t->now;
    transfer_key_t k = o->key;
    k.recipient = t->group->device;
    k.destination_object = t->saved.object;
    k.claim = o->probe;
    reply(t, TX_CHECK, k);
}

static void confirm_offer(transfer_t *t, const transfer_key_t *k)
{
    if (k->recipient != t->group->device || k->destination_object != t->saved.object) return;
    for (unsigned i = 0; i < GROUP_PEERS; ++i) {
        transfer_offer_t *o = &t->offers[i];
        if (!o->ready && transfer_same_offer(&o->key, k) && o->probe == k->claim) {
            o->key = *k; // Bind the UI handle to this recipient, object and discovery.
            o->ready = true;
            ++t->generation;
        }
    }
}

static void decide(transfer_t *t, const transfer_key_t *k)
{
    const transfer_saved_t *s = &t->saved;
    if (s->phase == TRANSFER_OFFERING && transfer_same_offer(&s->key, k)) {
        if (k->source_object != s->object || !current(t)) return;
        t->draft = *s;
        if (counter_take(&t->draft.model.active, &s->selection) != COUNTER_OK) return;
        t->draft.key = *k;
        t->draft.phase = TRANSFER_ACCEPTED;
        if (!commit(t)) return;
    }
    // Older decisions can be compacted only after an accepted receiver has
    // durably credited and acknowledged. Any other outstanding claim loses.
    if ((s->phase == TRANSFER_ACCEPTED || s->phase == TRANSFER_SENT) && transfer_same_key(&s->key, k))
        reply(t, TX_GRANT, *k);
    else
        reply(t, TX_REJECT, *k);
}

static void receive_decision(transfer_t *t, transfer_packet_kind_t kind, const transfer_key_t *k)
{
    const transfer_saved_t *s = &t->saved;
    remove_offer(t, k);
    if (!transfer_same_offer(&s->key, k) || s->key.destination_object != s->object || !current(t)) return;
    bool ours = transfer_same_key(&s->key, k);
    if (kind == TX_REJECT && !ours) return;
    if (s->phase == TRANSFER_CLAIMING) {
        t->draft = *s;
        if (kind == TX_GRANT && ours) {
            if (counter_give(&t->draft.model.active, &s->selection) != COUNTER_OK) return;
            t->draft.phase = TRANSFER_CREDITED;
        } else {
            t->draft.phase = TRANSFER_DECLINED;
        }
        if (!commit(t)) return;
    }
    if (kind == TX_GRANT && ours && s->phase == TRANSFER_CREDITED) reply(t, TX_ACK, *k);
}

void transfer_message(transfer_t *t, uint64_t from, const uint8_t *data, size_t len)
{
    transfer_packet_t p = {0};
    if (!connected(t) || !transfer_unpack(&p, data, len)) return;
    const transfer_key_t *k = &p.key;
    const transfer_saved_t *s = &t->saved;
    if (p.kind == TX_CHECK || p.kind == TX_CLAIM || p.kind == TX_ACK) {
        if (from != k->recipient || k->sender != t->group->device) return;
    } else if (from != k->sender || from == t->group->device) return;

    switch (p.kind) {
    case TX_OFFER: collect(t, &p); break;
    case TX_CHECK:
        if (s->phase == TRANSFER_OFFERING && transfer_same_offer(&s->key, k) && current(t))
            reply(t, TX_LIVE, *k);
        break;
    case TX_LIVE: confirm_offer(t, k); break;
    case TX_CLAIM: decide(t, k); break;
    case TX_GRANT: case TX_REJECT: case TX_WITHDRAW:
        receive_decision(t, p.kind, k);
        break;
    case TX_ACK:
        if (s->phase == TRANSFER_ACCEPTED && transfer_same_key(&s->key, k)) {
            t->draft = *s;
            t->draft.phase = TRANSFER_SENT;
            if (!commit(t)) return;
        }
        // Even after starting another transfer, answer a repeated receipt.
        // FINISH only unlocks an exact, already credited claim.
        t->settling = true;
        t->last_radio_work = t->now;
        reply(t, TX_FINISH, *k);
        break;
    case TX_FINISH:
        remove_offer(t, k);
        if (s->phase == TRANSFER_CREDITED && transfer_same_key(&s->key, k)) {
            t->draft = *s;
            t->draft.phase = TRANSFER_RECEIVED;
            commit(t);
        }
        break;
    }
}

void transfer_tick(transfer_t *t, uint32_t ms)
{
    t->now = ms;
    if (!connected(t)) return;
    for (unsigned i = 0; i < GROUP_PEERS; ++i)
        if (t->offers[i].key.sender && ms - t->offers[i].seen >= EXPIRE_MS)
            remove_offer(t, &t->offers[i].key);

    const transfer_saved_t *s = &t->saved;
    if (s->phase == TRANSFER_CANCELLED && t->withdrawals && s->group == t->observed_group &&
        (t->due || ms - t->last_tx >= RETRY_MS)) {
        t->due = false;
        t->last_tx = ms;
        --t->withdrawals;
        reply(t, TX_WITHDRAW, s->key);
    }
    if (!transfer_locked(t) || !current(t)) return;
    uint32_t period = s->phase == TRANSFER_OFFERING && s->selection.used > 1 ? PART_MS : RETRY_MS;
    if (!t->due && ms - t->last_tx < period) return;
    t->last_tx = ms;
    t->due = false;
    switch (s->phase) {
    case TRANSFER_OFFERING: {
        transfer_packet_t p = {.kind = TX_OFFER, .key = s->key, .count = s->selection.used,
                               .index = t->part, .item = s->selection.items[t->part]};
        if (transmit(t, &p)) {
            ++t->queued;
            t->queued_parts |= 1u << p.index;
        } else ++t->failed;
        t->part = (t->part + 1) % s->selection.used;
        break;
    }
    case TRANSFER_CLAIMING: reply(t, TX_CLAIM, s->key); break;
    case TRANSFER_ACCEPTED: reply(t, TX_GRANT, s->key); break;
    case TRANSFER_CREDITED: reply(t, TX_ACK, s->key); break;
    default: break;
    }
}
