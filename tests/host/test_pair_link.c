#include "pair_link.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { JOINER = 11, HOST = 22, TABLE = 33 };
static pair_link_t joiner, host;
static uint8_t gift[PAIR_GIFT_SIZE];
static unsigned adopts, sent;
static bool fail_rng, fail_store, lossy, relabel, corrupt;
static uint32_t now;
static struct frame { uint64_t from; size_t n; uint8_t b[250]; } air[32];
static unsigned count;

static bool random_bytes(void *ctx, uint8_t *bytes, size_t len)
{
    (void)ctx;
    static uint32_t x = 31;
    if (fail_rng) return false;
    while (len--) {
        x = x * 1664525u + 1013904223u;
        *bytes++ = x >> 24;
    }
    return true;
}

static bool contains(const uint8_t *data, size_t n, const void *needle, size_t size)
{
    for (size_t i = 0; i + size <= n; ++i)
        if (!memcmp(data + i, needle, size)) return true;
    return false;
}

static bool send_frame(void *ctx, const uint8_t *data, size_t len)
{
    pair_link_t *sender = ctx;
    assert(len <= 250 && count < 32);
    assert(!contains(data, len, gift, sizeof(gift)));
    if (joiner.status.code[0]) assert(!contains(data, len, joiner.status.code, 8));
    ++sent;
    if (lossy && sent % 5 == 1) return false;
    struct frame *f = &air[count++];
    f->from = sender->device;
    f->n = len;
    memcpy(f->b, data, len);
    if (relabel && f->b[3] != 1) {
        // Simulated transport aliases the approver at one endpoint. The
        // PAKE must still fail even though all routing fields now agree.
        if (sender == &host) f->from = f->b[28] = 44;
        else f->b[28] = HOST;
    }
    if (corrupt && f->b[3] == 3 && f->n > 43 && f->b[38] == 23)
        f->b[f->n - 1] ^= 1; // TLS application record authentication tag
    return true;
}

static bool adopt(void *ctx, const uint8_t *bytes)
{
    assert(ctx == &joiner && !memcmp(bytes, gift, sizeof(gift)));
    ++adopts;
    return !fail_store;
}

static pair_io_t io(pair_link_t *p)
{
    return (pair_io_t){p, random_bytes, send_frame, adopt};
}

static void deliver(struct frame f)
{
    pair_link_t *p = f.from == JOINER ? &host : &joiner;
    pair_link_receive(p, f.from, f.b, f.n);
}

static void advance(unsigned ticks)
{
    while (ticks--) {
        now += 20;
        pair_link_tick(&host, now);
        pair_link_tick(&joiner, now);
        unsigned pending = count;
        struct frame copy[32];
        memcpy(copy, air, pending * sizeof(copy[0]));
        count = 0;
        while (pending) {
            deliver(copy[--pending]);
            if (lossy && now % 3 == 1) deliver(copy[pending]);
        }
    }
}

static void setup(void)
{
    fail_rng = fail_store = lossy = relabel = corrupt = false;
    adopts = count = sent = 0;
    now = UINT32_MAX - 900;
    pair_link_host(&host, io(&host), HOST, TABLE);
    assert(pair_link_join(&joiner, io(&joiner), JOINER, TABLE, now));
    assert(strlen(joiner.status.code) == 8);
    advance(1);
    assert(host.status.state == PAIR_REQUEST && host.status.peer == JOINER);
}

int main(void)
{
    memset(gift, 0xa7, sizeof(gift));
    setup();
    assert(!pair_link_decide(&host, host.status.generation + 1, joiner.status.code, gift));
    assert(!pair_link_decide(&host, host.status.generation, "short", gift));
    assert(pair_link_decide(&host, host.status.generation, NULL, NULL));
    assert(count == 1);
    struct frame denied = air[0];
    count = 0; // Lose the initial denial. A repeated request must recover it.
    advance(40);
    assert(!adopts && joiner.status.state == PAIR_DENIED && !joiner.status.code[0]);

    setup();
    deliver(denied);
    assert(joiner.status.state == PAIR_COMPARE);
    lossy = true;
    assert(pair_link_decide(&host, host.status.generation, joiner.status.code, gift));
    advance(1500);
    assert(adopts == 1 && !joiner.status.code[0] && joiner.status.state == PAIR_TRUSTED);
    assert(host.status.state == PAIR_TRUSTED && sent > 10);

    for (int scenario = 0; scenario < 5; ++scenario) {
        setup();
        char digits[9];
        memcpy(digits, joiner.status.code, sizeof(digits));
        if (scenario == 0) digits[0] = digits[0] == '0' ? '1' : '0';
        relabel = scenario == 1;
        corrupt = scenario == 2;
        fail_store = scenario == 3;
        assert(pair_link_decide(&host, host.status.generation, digits, gift));
        if (scenario == 4) {
            advance(3);
            pair_link_reset(&joiner);
        }
        advance(6100);
        assert(adopts == (unsigned)fail_store);
        assert(joiner.status.state == (scenario == 4 ? PAIR_NONE : PAIR_FAILED));
        assert(!joiner.status.code[0] && !joiner.session && !host.session);
    }

    setup();
    advance(6100);
    assert(!adopts && joiner.status.state == PAIR_FAILED);
    fail_rng = true;
    assert(!pair_link_join(&joiner, io(&joiner), JOINER, TABLE, now));
    assert(!joiner.status.code[0]);
    pair_link_reset(&joiner);
    pair_link_reset(&host);
    puts("Device-bound TLS Join, loss, denial, expiry, cancellation and storage failure passed");
}
