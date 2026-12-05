#include "group_sim.h"
#include <assert.h>
#include <string.h>

static void legacy_u64(uint8_t *p, uint64_t n)
{
    for (unsigned j = 0; j < 8; ++j) p[j] = (uint8_t)(n >> (8*j));
}

size_t sim_legacy_member(uint8_t *out, uint64_t table, uint64_t writer, int font)
{
    // Original stable IDs in non-catalog order. Font was local and unversioned.
    const size_t len = 45 + 19 * (font < 0 ? 2 : 3);
    memset(out, 0, len);
    memcpy(out, "MS\1", 3);
    legacy_u64(out + 4, table);
    legacy_u64(out + 20, 14);
    memcpy(out + 28, "Table", 5);
    out[44] = font < 0 ? 2 : 3;
    out[45] = 2;
    out[47] = 71;
    legacy_u64(out + 48, 7);
    legacy_u64(out + 56, writer);
    out[64] = 1;
    out[66] = 18;
    legacy_u64(out + 67, 9);
    legacy_u64(out + 75, writer);
    if (font >= 0) {
        out[83] = 3;
        out[85] = (uint8_t)font;
    }
    return len;
}

static uint64_t edit_time(void *ctx)
{
    return ((sim_node_t *)ctx)->edit_ms;
}

static bool transmit(void *ctx, const uint8_t *bytes, size_t len)
{
    sim_node_t *node = ctx;
    sim_t *air = node->air;
    assert(node->on && len && len <= GROUP_FRAME_MAX);
    if (node->fail_send) return false;

    ++node->sends;
    if (len > air->largest_frame) air->largest_frame = len;
    unsigned recipients = 0;
    for (unsigned i = 0; i < SIM_NODES; ++i) {
        if (air->node[i].on && air->node[i].channel == node->channel && (node->links & (1u << i))) recipients |= 1u << i;
    }
    if (!recipients) return true;
    assert(air->pending < SIM_QUEUE);
    sim_frame_t *f = &air->queue[air->pending++];
    f->source = node->id;
    f->channel = node->channel;
    f->recipients = recipients;
    f->len = len;
    memcpy(f->bytes, bytes, len);
    return true;
}

static bool persist(void *ctx, const uint8_t *bytes, size_t len)
{
    sim_node_t *node = ctx;
    assert(node->on && len <= sizeof(node->flash));
    if (node->fail_store) return false;
    memcpy(node->flash, bytes, len);
    node->len = len;
    ++node->commits;
    return true;
}

static bool persist_game(void *ctx, const uint8_t *bytes, size_t len)
{
    sim_node_t *node = ctx;
    assert(node->on && len && len <= sizeof(node->game_flash));
    // Model an adapter unable to tell which side of an atomic write survived.
    if (node->uncertain_store) node->transfer.uncertain = true;
    if (node->fail_store) return false;
    memcpy(node->game_flash, bytes, len);
    node->game_len = len;
    ++node->game_commits;
    return !node->uncertain_store;
}

static void apply(void *ctx, uint16_t id, uint8_t value)
{
    sim_node_t *node = ctx;
    const preference_t *pref = pref_find(id);
    assert(pref && pref->valid(value));
    for (unsigned i = 0; i < PREF_COUNT; ++i)
        if (pref_at(i) == pref) node->applied[i] = value;
    ++node->applies;
}

static void receive_message(void *ctx, uint64_t source, uint16_t topic,
                            const uint8_t *bytes, size_t len)
{
    sim_node_t *node = ctx;
    assert(len <= sizeof(node->message));
    node->sender = source;
    node->topic = topic;
    node->message_len = len;
    if (len) memcpy(node->message, bytes, len);
    ++node->messages;
    if (node->transfers && topic == TRANSFER_TOPIC)
        transfer_message(&node->transfer, source, bytes, len);
}

void sim_off(sim_node_t *node)
{
    sim_t *air = node->air;
    unsigned index = node - air->node;
    for (unsigned i = 0; i < air->pending; ++i) air->queue[i].recipients &= ~(1u << index);
    node->on = false;
    memset(&node->group, 0, sizeof(node->group));
    memset(&node->transfer, 0, sizeof(node->transfer));
    tracker_reset(&node->tracker);
}

void sim_enable_transfers(sim_node_t *node)
{
    assert(node->on);
    node->transfers = true;
    assert(transfer_init(&node->transfer, &node->group, &node->tracker,
                         ++node->next_seed, persist_game, node,
                         node->game_len ? node->game_flash : NULL, node->game_len));
}

void sim_boot(sim_node_t *node)
{
    sim_off(node);
    node->on = true;
    node->ms = 0;
    group_io_t io = {
        .ctx = node, .send = transmit, .store = persist,
        .apply = apply, .message = receive_message, .edit_time = edit_time,
    };
    if (node->restore) assert(node->restore(node, io));
    else assert(group_init(&node->group, node->id, io, NULL,
                      node->len ? node->flash : NULL, node->len));
    for (unsigned i = 0; i < PREF_COUNT; ++i) {
        uint16_t id = pref_at(i)->id;
        node->applied[i] = id == PREF_RADIO ? group_radio_enabled(&node->group)
                                           : group_value(&node->group, id);
    }
    if (node->transfers) sim_enable_transfers(node);
}

void sim_connect(sim_t *air, unsigned a, unsigned b, bool connected)
{
    assert(a < SIM_NODES && b < SIM_NODES && a != b);
    if (connected) {
        air->node[a].links |= 1u << b;
        air->node[b].links |= 1u << a;
    } else {
        air->node[a].links &= ~(1u << b);
        air->node[b].links &= ~(1u << a);
    }
}

void sim_init(sim_t *air, unsigned count)
{
    assert(count <= SIM_NODES);
    memset(air, 0, sizeof(*air));
    for (unsigned i = 0; i < SIM_NODES; ++i) {
        sim_node_t *node = &air->node[i];
        node->air = air;
        node->id = UINT64_C(0x020000000010) + i;
        node->next_seed = node->id << 16;
        for (unsigned j = 0; j < i; ++j) sim_connect(air, i, j, true);
        if (i < count) sim_boot(node);
    }
}

void sim_tick(sim_t *air, uint32_t ms)
{
    for (unsigned i = 0; i < SIM_NODES; ++i) {
        sim_node_t *node = &air->node[i];
        if (node->edit_ms) node->edit_ms += ms;
        if (!node->on) continue;
        node->ms += ms;
        if (node->service) node->service(node);
        group_tick(&node->group, node->ms);
        if (node->transfers) transfer_tick(&node->transfer, node->ms);
    }
}

sim_frame_t sim_take(sim_t *air, unsigned index)
{
    assert(index < air->pending);
    sim_frame_t f = air->queue[index];
    --air->pending;
    memmove(air->queue + index, air->queue + index + 1,
            (air->pending - index) * sizeof(f));
    return f;
}

void sim_deliver(sim_t *air, const sim_frame_t *f)
{
    assert(f->len <= sizeof(f->bytes));
    for (unsigned i = 0; i < SIM_NODES; ++i) {
        sim_node_t *node = &air->node[i];
        if (node->on && node->channel == f->channel && (f->recipients & (1u << i))) {
            if (node->hear) node->hear(node, f);
            group_receive(&node->group, f->source, f->bytes, f->len);
        }
    }
}

void sim_flush(sim_t *air)
{
    unsigned delivered = 0;
    while (air->pending) {
        assert(++delivered < 1024); // An immediate reply loop must fail instead of hanging.
        sim_frame_t frame = sim_take(air, 0);
        sim_deliver(air, &frame);
    }
}

void sim_run(sim_t *air, uint32_t ms)
{
    while (ms) {
        uint32_t step = ms < 50 ? ms : 50;
        sim_tick(air, step);
        sim_flush(air);
        ms -= step;
    }
}
