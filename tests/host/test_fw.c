#include "fw_peer.h"
#include "https_tls.h"
#include <stdlib.h>
#include "fw_fixtures.h"
#include "group_sim.h"
#include "mbedtls/md.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

// Simulate flash and IDF's two boot targets. The descriptor check below
// models inspect; ESP image checksum/segment parsing stays in IDF.
#ifdef FW_REAL_ASSETS
enum { CAP = 4 * 1024 * 1024 };
#else
enum { CAP = 16384, FIXTURE = 8195 };
#endif

typedef struct {
    fw_manifest_t m;
    uint32_t len;
    uint8_t image[CAP];
} slot_t;
typedef struct {
    slot_t slots[2];
    unsigned active, begins, aborts, selections, confirms, rollbacks;
    unsigned running_reads, bytes_written;
    unsigned started[FW_READ_DOWNLOAD + 1], completed[FW_READ_DOWNLOAD + 1];
    fw_read_t reading;
    uint8_t percent;
    bool open, fail_save, fail_select, fail_confirm;
    fw_record_t saved;
    fw_install_t f;
    fw_peer_t peer;
} device_t;

static slot_t base, update;
enum { SEATS = GROUP_PEERS + 1 };
static device_t devices[SEATS];
static sim_t air;

static slot_t *slot(void *ctx, bool running)
{
    device_t *d = ctx;
    return &d->slots[d->active ^ !running];
}

static bool manifest(void *ctx, bool running, fw_manifest_t *m)
{
    *m = slot(ctx, running)->m;
    return true;
}

static bool read_slot(void *ctx, bool running, uint32_t off, uint8_t *dst, size_t n)
{
    slot_t *s = slot(ctx, running);
    if (off > s->len || n > s->len - off) return false;
    if (running) ++((device_t *)ctx)->running_reads;
    memcpy(dst, s->image + off, n);
    return true;
}

static bool inspect(void *ctx, bool running, uint32_t version, uint32_t len)
{
    slot_t *s = slot(ctx, running);
    char text[32] = {0};
    snprintf(text, sizeof text, "%u", (unsigned)version);
#ifdef FW_REAL_ASSETS
    if (len != (version == fw_version(&base.m) ? base.len : update.len)) return false;
#else
    if (len != FIXTURE) return false;
#endif
    return s->len == len && len >= 112 && !memcmp(s->image + 48, text, 32) &&
           !memcmp(s->image + 80, "lvgl_demo_v9", sizeof "lvgl_demo_v9");
}

static bool begin(void *ctx)
{
    device_t *d = ctx;
    assert(!d->open);
    ++d->begins;
    d->open = true;
    slot(d, false)->m = (fw_manifest_t){0};
    slot(d, false)->len = 0;
    return true;
}

static bool append(void *ctx, const uint8_t *bytes, size_t n)
{
    device_t *d = ctx;
    slot_t *s = slot(d, false);
    assert(d->open && n <= FW_CHUNK && n <= CAP - s->len);
    memcpy(s->image + s->len, bytes, n);
    s->len += n;
    d->bytes_written += n;
    return true;
}

static bool finish(void *ctx)
{
    device_t *d = ctx;
    assert(d->open);
    d->open = false;
    return true;
}

static void cancel(void *ctx)
{
    device_t *d = ctx;
    ++d->aborts;
    finish(ctx);
}

static bool seal(void *ctx, const fw_manifest_t *m)
{
    device_t *d = ctx;
    assert(!d->open);
    slot(ctx, false)->m = *m;
    return true;
}

static bool save(void *ctx, const fw_record_t *r)
{
    device_t *d = ctx;
    if (d->fail_save) return false;
    d->saved = *r;
    return true;
}

static bool select_next(void *ctx)
{
    device_t *d = ctx;
    assert(d->saved.phase == FW_TRIAL);
    if (d->fail_select) return false;
    ++d->selections;
    return true;
}

static bool confirm(void *ctx)
{
    device_t *d = ctx;
    if (d->fail_confirm) return false;
    ++d->confirms;
    return true;
}

static void rollback(void *ctx)
{
    ++((device_t *)ctx)->rollbacks;
}

static void read_progress(void *ctx, fw_read_t image, uint8_t percent)
{
    device_t *d = ctx;
    assert(image <= FW_READ_DOWNLOAD && percent <= 100);
    if (!percent) {
        d->reading = image;
        ++d->started[image];
    } else {
        assert(d->reading == image && percent > d->percent);
        if (percent == 100) ++d->completed[image];
    }
    d->percent = percent;
}

static bool boot(device_t *d, bool trial, bool good, bool power, bool safe)
{
    d->open = false; // volatile writer lost on power failure
    fw_io_t io = {
        .ctx = d, .capacity = CAP, .manifest = manifest, .read = read_slot, .inspect = inspect,
        .begin = begin, .write = append, .finish = finish, .abort = cancel, .seal = seal,
        .save = save, .select = select_next, .confirm = confirm, .rollback = rollback,
        .read_progress = read_progress,
    };
    return fw_boot(&d->f, io, d->saved, trial, good, power, safe);
}

static void fresh(device_t *d, const slot_t *s)
{
    memset(d, 0, sizeof *d);
    d->slots[0] = *s;
    assert(boot(d, false, true, true, true));
    assert(d->f.healthy && d->saved.phase == FW_IDLE);
    assert(d->completed[FW_READ_RUNNING] == 1 && !d->started[FW_READ_STAGED]);
}

// A bounded, independent memory source, with different chunk boundaries
// from the peer source. Both use the same offer/feed/choose path.
static bool stream(device_t *d, const fw_manifest_t *m, const uint8_t *bytes, size_t n)
{
    if (n != fw_length(m) || !fw_offer(&d->f, m)) return false;
    for (size_t pos = 0; pos < n;) {
        size_t take = n - pos < 139 ? n - pos : 139;
        if (!fw_feed(&d->f, pos, bytes + pos, take)) {
            fw_cancel(&d->f);
            return false;
        }
        pos += take;
    }
    return d->saved.phase == FW_READY;
}

static void verify_trial(device_t *d)
{
    assert(d->f.restarting && d->selections == 1 && !d->confirms);
    d->active ^= 1;
    assert(boot(d, true, true, false, true));
    assert(d->confirms == 1 && d->saved.phase == FW_IDLE);
    assert(d->saved.accepted == fw_version(&update.m) && d->f.healthy);
    assert(!memcmp(&slot(d, true)->m, &update.m, sizeof update.m));
    assert(!memcmp(slot(d, true)->image, update.image, update.len));
}

static void memory_source(void)
{
    device_t *d = devices;
    fresh(d, &base);
    assert(!stream(d, &update.m, update.image, update.len - 1));
    assert(stream(d, &update.m, update.image, update.len));
    assert(!fw_choose(&d->f, true, false)); // unresolved handoff
    d->fail_save = true;
    assert(!fw_choose(&d->f, true, true) && !d->selections);
    d->fail_save = false;
    d->fail_select = true;
    assert(!fw_choose(&d->f, true, true) && d->saved.phase == FW_READY);
    d->fail_select = false;
    assert(fw_choose(&d->f, false, true));
    assert(!fw_choose(&d->f, true, true)); // no second choice
    assert(boot(d, false, true, false, true)); // watchdog or software reset
    assert(boot(d, false, true, true, false)); // power but unresolved
    assert(!d->selections && d->saved.phase == FW_DEFERRED);
    assert(boot(d, false, true, true, true));
    assert(d->completed[FW_READ_RUNNING] == 4 && d->completed[FW_READ_STAGED] == 3);
    assert(d->completed[FW_READ_RESTART] == 3); // also read before the failed save and failed selection
    verify_trial(d);
    assert(!fw_offer(&d->f, &base.m) && !fw_offer(&d->f, &update.m));
    printf("Memory source: %u bytes, durable deferral, safe activation and confirmation passed.\n",
           (unsigned)update.len);
}

#ifndef FW_REAL_ASSETS
static void fixture(slot_t *s, fw_manifest_t m)
{
    s->m = m;
    s->len = FIXTURE;
    for (unsigned j = 0; j < FIXTURE; ++j) s->image[j] = j * 37 + fw_version(&m);
    memset(s->image + 48, 0, 64);
    snprintf((char *)s->image + 48, 32, "%u", (unsigned)fw_version(&m));
    memcpy(s->image + 80, "lvgl_demo_v9", sizeof "lvgl_demo_v9");
}

static void reject(void)
{
    device_t *d = devices;
    fresh(d, &base);
    assert(!fw_offer(&d->f, &v1));
    assert(!fw_offer(&d->f, &wrong_board));
    assert(!fw_offer(&d->f, &wrong_project));
    assert(!fw_offer(&d->f, &wrong_key));
    fw_manifest_t forged = v2;
    forged.bytes[143] ^= 1;
    assert(!fw_offer(&d->f, &forged));
    forged = v2;
    forged.bytes[4]++;
    assert(!fw_offer(&d->f, &forged));
    assert(!fw_authentic(&v2, FIXTURE - 1) && !d->begins);
    assert(!stream(d, &wrong_descriptor, base.image, base.len));
    update.image[update.len] = 'x';
    assert(!stream(d, &trailing, update.image, update.len + 1));
    update.image[2000] ^= 1;
    assert(!stream(d, &v2, update.image, update.len));
    update.image[2000] ^= 1;
    assert(d->aborts == 3 && !d->open && !d->selections && d->saved.phase == FW_IDLE);

    assert(fw_offer(&d->f, &v2));
    assert(!fw_feed(&d->f, 1, update.image, 1));
    assert(!fw_feed(&d->f, 0, update.image, FW_CHUNK + 1));
    for (unsigned j = 0; j + FW_CHUNK < FIXTURE; j += FW_CHUNK)
        assert(fw_feed(&d->f, j, update.image + j, FW_CHUNK));
    unsigned pos = d->f.offset;
    assert(!fw_feed(&d->f, pos, update.image + pos, FIXTURE - pos + 1));
    assert(boot(d, false, true, true, true)); // power lost before final chunk
    assert(!d->open && !d->selections && d->saved.phase == FW_IDLE);
    assert(stream(d, &v2, update.image, update.len));
    slot(d, false)->image[4] ^= 1; // corruption after verification
    assert(!fw_choose(&d->f, true, true) && !d->selections);
    slot(d, true)->image[4] ^= 1;
    assert(!boot(d, false, true, true, true));
    assert(d->reading == FW_READ_RUNNING && d->percent > 0 && d->percent < 100);
    assert(d->started[FW_READ_RUNNING] == d->completed[FW_READ_RUNNING] + 1);
    uint8_t byte;
    assert(!fw_serve(&d->f, 0, &byte, 1));
    puts("Rejected wrong key, signature, board, project, version, descriptor, digest and length. "
         "Interrupted staging recovered; corrupt flash could neither activate nor serve.");
}
#endif

// A power cut or failed policy write can leave a complete signed slot
// without READY. Recover the offer, but never infer a restart choice.
static void recover_sealed(void)
{
    device_t *d = devices;
    fresh(d, &base);
    d->fail_save = true;
    assert(!stream(d, &update.m, update.image, update.len));
    assert(d->f.verification_failed && d->saved.phase == FW_IDLE && !d->open);
    assert(fw_same_image(&slot(d, false)->m, &update.m));
    d->fail_save = false;
    assert(boot(d, false, true, true, true));
    assert(d->saved.phase == FW_READY && d->saved.candidate == fw_version(&update.m));
    assert(!d->selections && !d->f.restarting && d->begins == 1);
    d->fail_save = true;
    assert(!fw_choose(&d->f, false, true));
    d->fail_save = false;
    assert(boot(d, false, true, true, true));
    assert(d->saved.phase == FW_READY && !d->selections && !d->f.restarting);
    assert(fw_choose(&d->f, false, true));
    assert(boot(d, false, true, false, true));
    assert(d->saved.phase == FW_DEFERRED && !d->selections);
    assert(boot(d, false, true, true, true));
    verify_trial(d);
}

static void rollback_cases(void)
{
    device_t *d = devices;
    for (unsigned failure = 0; failure < 3; ++failure) {
        fresh(d, &base);
        *slot(d, false) = update; // external USB seed
        assert(boot(d, false, true, false, true) && d->saved.phase == FW_READY);
        assert(fw_choose(&d->f, true, true));
        if (failure != 2) {
            d->active = 1;
            d->fail_confirm = failure == 1;
            assert(!boot(d, true, failure != 0, false, true));
            assert(d->rollbacks == 1 && !d->confirms && !d->f.healthy);
        } // case 2 models a reset before any application code can run
        d->active = 0;
        assert(boot(d, false, true, false, true));
        assert(d->f.failed_trial == fw_version(&update.m));
        assert(boot(d, false, true, true, true));
        assert(!d->f.failed_trial); // no repeat on a later ordinary boot
        assert(d->f.healthy && d->saved.accepted == fw_version(&base.m));
        assert(d->saved.failed == fw_version(&update.m) && d->saved.phase == FW_IDLE);
        assert(!fw_offer(&d->f, &update.m));
#ifndef FW_REAL_ASSETS
        assert(fw_offer(&d->f, &v3));
        fw_cancel(&d->f);
#endif
    }
    fresh(d, &base);
    assert(stream(d, &update.m, update.image, update.len) && fw_choose(&d->f, true, true));
    d->active = 1;
    d->fail_save = true;
    assert(!boot(d, true, true, false, true) && d->confirms == 1);
    d->fail_save = false;
    assert(boot(d, false, true, false, true));
    assert(!d->f.failed_trial && !d->saved.failed && d->saved.accepted == fw_version(&update.m));
    puts("USB seed, failed self-test, failed confirmation, pre-confirmation crash, "
         "failed-version suppression and post-confirmation recovery passed.");
}

static void load(const char *path, void *dst, size_t n)
{
    FILE *file = fopen(path, "rb");
    assert(file && fread(dst, 1, n, file) == n && fgetc(file) == EOF && !ferror(file));
    assert(!fclose(file));
}

static void asset(slot_t *s, const char *manifest_path, const char *image_path)
{
    load(manifest_path, &s->m, FW_MANIFEST);
    assert(fw_authentic(&s->m, CAP));
    s->len = fw_length(&s->m);
    load(image_path, s->image, s->len);
}

// Capture actual wire traffic separately from normal group reconciliation.
enum { W_QUERY = 0x21, W_INFO, W_READ, W_DATA };
typedef struct {
    unsigned count;
    size_t len;
    uint8_t bytes[GROUP_MESSAGE_MAX];
} peer_packet_t;
static peer_packet_t packet_log[SEATS][4];

static bool send(void *ctx, const uint8_t *bytes, size_t n)
{
    sim_node_t *node = ctx;
    assert(n && n <= GROUP_MESSAGE_MAX - GROUP_TAG_SIZE);
    assert(bytes[0] >= W_QUERY && bytes[0] <= W_DATA);
    peer_packet_t *packet = &packet_log[node - air.node][bytes[0] - W_QUERY];
    ++packet->count;
    packet->len = n;
    memcpy(packet->bytes, bytes, n);
    return group_send(&node->group, FW_PEER_TOPIC, bytes, n);
}

static void receive(void *ctx, uint64_t from, uint16_t topic, const uint8_t *bytes, size_t n)
{
    sim_node_t *node = ctx;
    if (topic == FW_PEER_TOPIC)
        fw_peer_receive(&devices[node - air.node].peer, from, bytes, n);
}

// The group adapter supplies the key. This isolated fixture authenticates
// source and complete envelope using a common test key for all simulated seats.
static bool fixture_tag(void *ctx, uint64_t source, const uint8_t *bytes, size_t n,
                        uint8_t tag[GROUP_TAG_SIZE])
{
    (void)ctx;
    static const uint8_t key[] = "offline transport test only";
    uint8_t input[8 + GROUP_FRAME_MAX], mac[32];
    assert(n <= GROUP_FRAME_MAX);
    for (unsigned j = 0; j < 8; ++j) input[j] = source >> (8 * j);
    memcpy(input + 8, bytes, n);
    if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, sizeof key,
                        input, n + 8, mac)) return false;
    memcpy(tag, mac, GROUP_TAG_SIZE);
    return true;
}

static void bind_peer(unsigned index)
{
    sim_node_t *node = &air.node[index];
    device_t *d = devices + index;
    node->group.io.message = receive;
    node->group.io.authenticated_topic = FW_PEER_TOPIC;
    node->group.auth_tag = fixture_tag;
    static uint64_t boot;
    fw_peer_init(&d->peer, &d->f, node->id, send, node);
    fw_peer_seed(&d->peer, ++boot << 32);
}

static unsigned dropped, duplicated, frames;
static void step(bool loss)
{
    sim_tick(&air, 20);
    for (unsigned j = 0; j < SEATS; ++j)
        if (air.node[j].on)
            fw_peer_tick(&devices[j].peer, air.node[j].ms);
    while (air.pending) {
        sim_frame_t f = sim_take(&air, air.pending - 1);
        ++frames;
        if (loss && !(frames % 23)) {
            ++dropped;
            continue;
        }
        sim_deliver(&air, &f);
        if (loss && !(frames % 11)) {
            sim_deliver(&air, &f);
            ++duplicated;
        }
    }
}

static void members(unsigned count, bool second_source)
{
    assert(count >= 3 && count <= SEATS);
    sim_init(&air, count);
    assert(group_create(&air.node[0].group, 1234, "Table"));
    for (unsigned j = 1; j < count; ++j) group_discover(&air.node[j].group, true);
    sim_run(&air, 3000);
    for (unsigned j = 1; j < count; ++j) assert(group_join(&air.node[j].group, 1234));
    sim_run(&air, 3000);
    for (unsigned j = 0; j < count; ++j) {
        assert(air.node[j].group.saved.id == 1234);
        fresh(devices + j, j == 0 || (j == 2 && second_source) ? &update : &base);
        bind_peer(j);
        air.node[j].ms = UINT32_MAX - 800;
    }
    dropped = duplicated = frames = 0;
    memset(packet_log, 0, sizeof packet_log);
}

static void table(bool second_source)
{
    members(3, second_source);
    sim_connect(&air, 0, 2, false);
    sim_connect(&air, 1, 2, false);
}

// These transport tests act as the local owner. Only an explicit second
// call approves a particular discovered manifest. The service tests cover
// ranking, cancellation, expiry and user actions across both sources.
typedef struct {
    uint64_t nonce, source;
    unsigned replies;
    fw_manifest_t image;
} peer_choice_t;
static peer_choice_t discovered[SEATS];
static uint64_t check_nonce;

static void saw_peer(void *ctx, uint64_t from, const fw_manifest_t *m)
{
    peer_choice_t *choice = ctx;
    ++choice->replies;
    if (!fw_same_image(m, &update.m) || !fw_authentic(m, CAP)) return;
    choice->source = from;
    choice->image = *m;
}

static void discover_peer(unsigned index)
{
    peer_choice_t *choice = &discovered[index];
    *choice = (peer_choice_t){.nonce = ++check_nonce};
    fw_peer_check(&devices[index].peer, choice->nonce, saw_peer, choice);
}

static void approve_peer(unsigned index)
{
    peer_choice_t *choice = &discovered[index];
    fw_peer_t *peer = &devices[index].peer;
    assert(choice->source);
    fw_peer_stop(peer);
    assert(fw_peer_download(peer, choice->source, choice->nonce, &choice->image));
    assert(!fw_peer_download(peer, choice->source, choice->nonce, &choice->image));
}

static void request_peer(unsigned index)
{
    discover_peer(index);
    for (unsigned j = 0; j < 250 && !discovered[index].source; ++j) step(false);
    approve_peer(index);
}

static void authenticated_peer_packets(void)
{
    table(false);
    tracker_group_t *a = &air.node[0].group, *b = &air.node[1].group;
    fw_peer_t *server = &devices[0].peer;
    uint8_t query[9] = {W_QUERY, 1}, oversized[GROUP_MESSAGE_MAX - GROUP_TAG_SIZE + 1] = {0};
    assert(!group_send(b, FW_PEER_TOPIC, oversized, sizeof oversized));
    b->auth_tag = NULL;
    assert(!group_send(b, FW_PEER_TOPIC, query, sizeof query));
    b->auth_tag = fixture_tag;
    assert(group_send(b, FW_PEER_TOPIC, query, sizeof query) && air.pending == 1);
    sim_frame_t f = sim_take(&air, 0);
    assert(f.len == GROUP_WIRE_HEADER + 2 + sizeof query + GROUP_TAG_SIZE);

    group_receive(a, f.source, f.bytes, f.len - GROUP_TAG_SIZE); // missing tag
    group_receive(a, air.node[2].id, f.bytes, f.len); // forged sender
    f.bytes[GROUP_WIRE_HEADER + 3] ^= 2; // changed nonce
    group_receive(a, f.source, f.bytes, f.len);
    f.bytes[GROUP_WIRE_HEADER + 3] ^= 2;
    f.bytes[f.len - 1] ^= 1; // damaged tag
    group_receive(a, f.source, f.bytes, f.len);
    f.bytes[f.len - 1] ^= 1;
    a->auth_tag = NULL;
    group_receive(a, f.source, f.bytes, f.len);
    a->auth_tag = fixture_tag;
    assert(!fw_peer_busy(server));

    group_receive(a, f.source, f.bytes, f.len);
    assert(fw_peer_busy(server)); // control with the untouched envelope
}

// Capture a byte-identical authenticated request for replay through the
// group decoder. Neither changing membership nor a reset changes the test key.
static sim_frame_t capture_request(const peer_packet_t *packet)
{
    sim_connect(&air, 0, 1, true);
    assert(!air.pending && group_send(&air.node[1].group, FW_PEER_TOPIC, packet->bytes, packet->len));
    sim_frame_t frame = sim_take(&air, 0);
    sim_connect(&air, 0, 1, false);
    return frame;
}

static void stale_session(const peer_packet_t *req)
{
    device_t *a = devices;
    sim_frame_t query = capture_request(&packet_log[1][W_QUERY - W_QUERY]);
    sim_frame_t read = capture_request(req);
    peer_packet_t *info = &packet_log[0][W_INFO - W_QUERY];
    uint32_t now = air.node[0].ms;
    // Replaying discovery just before expiry must not extend the lease.
    fw_peer_tick(&a->peer, now + 590000);
    sim_deliver(&air, &query);
    fw_peer_tick(&a->peer, now + 590020);
    now += 600000;
    for (unsigned reset = 0; reset < 3; ++reset) {
        if (reset == 1) fw_peer_reset(&a->peer); // membership turnover
        if (reset == 2) {
            assert(boot(a, false, true, false, true));
            bind_peer(0); // new boot randomness
        }
        unsigned before = a->running_reads, replies = info->count;
        fw_peer_tick(&a->peer, now);
        sim_deliver(&air, &read);
        assert(!fw_peer_busy(&a->peer));
        sim_deliver(&air, &query);
        fw_peer_tick(&a->peer, now + 20);
        assert(info->count == replies + 1);
        // The same requester nonce can solicit fresh metadata, but the
        // original READ cannot echo the newly issued responder challenge.
        assert(memcmp(info->bytes + 17, req->bytes + 21, 8));
        sim_deliver(&air, &read);
        fw_peer_tick(&a->peer, now + 40);
        assert(!fw_peer_busy(&a->peer) && a->running_reads == before);
        now += 100;
    }
    fw_peer_init(&a->peer, &a->f, air.node[0].id, send, &air.node[0]);
    fw_peer_seed(&a->peer, 0); // unavailable boot entropy fails closed
    sim_deliver(&air, &query);
    assert(!fw_peer_busy(&a->peer));
    puts("Authenticated QUERY + READ replay after expiry, membership reset and reboot read zero blocks.");
}

static void manual_peer_packets(void)
{
    table(false);
    device_t *a = devices, *b = devices + 1;
    uint64_t sender = air.node[0].id, client = air.node[1].id, stranger = air.node[2].id;
    unsigned reads = a->running_reads;
    // Ordinary group traffic, a clock wrap, a day idle, reconnect and an
    // unsolicited old-style announcement cannot start firmware discovery.
    uint8_t legacy[1 + FW_MANIFEST] = {0x11};
    memcpy(legacy + 1, update.m.bytes, FW_MANIFEST);
    fw_peer_receive(&b->peer, sender, legacy, sizeof legacy);
    for (unsigned h = 0; h < 24; ++h) {
        sim_connect(&air, 0, 1, h % 2);
        sim_tick(&air, 3600000);
        sim_flush(&air);
        step(false);
    }
    for (unsigned j = 0; j < 3; ++j)
        for (unsigned k = 0; k < 4; ++k) assert(!packet_log[j][k].count);
    assert(!fw_peer_busy(&a->peer) && !fw_peer_busy(&b->peer));

    discover_peer(1);
    for (unsigned j = 0; j < 250; ++j) step(false);
    assert(discovered[1].source == sender && packet_log[1][0].count == 5);
    peer_packet_t info = packet_log[0][W_INFO - W_QUERY];
    assert(info.count && !packet_log[1][W_READ - W_QUERY].count);
    unsigned replies = discovered[1].replies;
    fw_peer_stop(&b->peer); // declined
    fw_peer_receive(&b->peer, sender, info.bytes, info.len);
    assert(discovered[1].replies == replies);
    discover_peer(1);
    step(false); // new query emitted, no answer yet
    fw_peer_receive(&b->peer, sender, info.bytes, info.len); // stale nonce
    assert(!discovered[1].replies);
    step(false);
    assert(discovered[1].source == sender);
    info = packet_log[0][W_INFO - W_QUERY];
    replies = discovered[1].replies;
    info.bytes[1] ^= 1; // wrong destination
    fw_peer_receive(&b->peer, sender, info.bytes, info.len);
    info.bytes[1] ^= 1;
    fw_peer_receive(&b->peer, sender, info.bytes, info.len - 1);
    assert(discovered[1].replies == replies);
    assert(!b->begins && !b->bytes_written && !b->selections && b->saved.phase == FW_IDLE);
    assert(a->running_reads == reads && !packet_log[0][W_DATA - W_QUERY].count);
    assert(!packet_log[1][W_READ - W_QUERY].count);
    puts("24 idle hours and reunion: zero firmware traffic. Discovery, decline and stale replies: "
         "zero block requests, running-image reads, writer opens, bytes written or selections.");

    // Isolate the next exchange and inject malformed and replayed packets.
    sim_connect(&air, 0, 1, false);
    approve_peer(1);
    step(false);
    peer_packet_t req = packet_log[1][W_READ - W_QUERY];
    assert(req.count == 1 && b->begins == 1 && fw_peer_busy(&b->peer));
    fw_peer_receive(&a->peer, stranger, req.bytes, req.len);
    fw_peer_receive(&a->peer, client, req.bytes, req.len - 1);
    req.bytes[9] ^= 1;
    fw_peer_receive(&a->peer, client, req.bytes, req.len);
    req.bytes[9] ^= 1;
    req.bytes[req.len - 1] ^= 1; // last byte of the signed digest
    fw_peer_receive(&a->peer, client, req.bytes, req.len);
    req.bytes[req.len - 1] ^= 1;
    step(false);
    assert(!fw_peer_busy(&a->peer) && a->running_reads == reads);
    fw_peer_receive(&a->peer, client, req.bytes, req.len);
    assert(fw_peer_busy(&a->peer));
    step(false);
    peer_packet_t data = packet_log[0][W_DATA - W_QUERY];
    assert(data.count == 1 && a->running_reads == reads + 1 && fw_peer_busy(&a->peer));
    fw_peer_receive(&b->peer, stranger, data.bytes, data.len);
    fw_peer_receive(&b->peer, sender, data.bytes, data.len - 1);
    data.bytes[9] ^= 1;
    fw_peer_receive(&b->peer, sender, data.bytes, data.len);
    data.bytes[9] ^= 1;
    assert(!b->bytes_written);
    fw_peer_receive(&b->peer, sender, data.bytes, data.len);
    unsigned written = b->bytes_written;
    assert(written && b->f.offset == written);
    fw_peer_stop(&b->peer);
    fw_peer_receive(&b->peer, sender, data.bytes, data.len);
    assert(!b->open && b->aborts == 1 && b->bytes_written == written && !b->selections);

    stale_session(&req);
}

static void until_partial(void)
{
    request_peer(1);
    for (unsigned t = 0; t < 500 && devices[1].f.offset < 3 * FW_CHUNK; ++t) step(false);
    assert(devices[1].f.writing && devices[1].f.offset >= 3 * FW_CHUNK);
}

static void until_ready(unsigned index)
{
    device_t *d = devices + index;
    if (d->saved.phase == FW_IDLE && !d->peer.downloading) request_peer(index);
    for (unsigned t = 0; t < 300000 && d->saved.phase != FW_READY; ++t) step(true);
    assert(d->saved.phase == FW_READY && !d->selections);
    assert(!memcmp(slot(d, false)->image, update.image, update.len));
    // A complete candidate is never the running source until confirmed.
    uint8_t bytes[FW_CHUNK];
    assert(fw_serve(&d->f, 0, bytes, sizeof bytes));
    assert(!memcmp(bytes, base.image, sizeof bytes));
    assert(!fw_serve(&d->f, base.len, bytes, 1));
    assert(fw_choose(&d->f, true, true));
    assert(!fw_serve(&d->f, 0, bytes, 1));
    verify_trial(d);
    sim_boot(&air.node[index]);
    bind_peer(index);
}

static void cascade(void)
{
    table(false);
    until_partial();
    // First source disappears. Only the current block is retried.
    sim_off(&air.node[0]);
    peer_packet_t *reads = &packet_log[1][W_READ - W_QUERY];
    unsigned before = reads->count;
    for (unsigned j = 0; j < 2100; ++j) step(false);
    assert(reads->count - before <= 5);
    assert(!devices[1].open && devices[1].aborts == 1 && devices[1].saved.phase == FW_IDLE);
    sim_boot(&air.node[0]);
    bind_peer(0);
    before = reads->count;
    for (unsigned j = 0; j < 1000; ++j) step(false);
    assert(reads->count == before && devices[1].begins == 1); // reunion cannot retry
    until_ready(1);
    assert(devices[1].begins == 2 && !devices[2].begins);
    sim_off(&air.node[0]); // A permanently leaves before C can hear B
    sim_connect(&air, 1, 2, true);
    until_ready(2);
    assert(devices[2].begins == 1 && dropped && duplicated);
    assert(air.largest_frame == GROUP_FRAME_MAX);
    printf("A to B, then B to C without A: %u bytes each, %u dropped, %u duplicated, "
           "%zu-byte largest group frame, %zu-byte host peer state.\n",
           (unsigned)update.len, dropped, duplicated, air.largest_frame, sizeof(fw_peer_t));
}

static void full_table(void)
{
    members(SEATS, false);
    // Only B can hear A. C through H miss both A's firmware and settings.
    for (unsigned j = 2; j < SEATS; ++j) {
        sim_connect(&air, 0, j, false);
        sim_connect(&air, 1, j, false);
    }
    assert(group_save(&air.node[0].group, PREF_BRIGHTNESS, 56));
    assert(group_save(&air.node[0].group, PREF_THEME, 19));
    until_ready(1);
    assert(!air.pending);
    sim_off(&air.node[0]);
    for (unsigned j = 2; j < SEATS; ++j) {
        assert(!devices[j].begins);
        assert(group_value(&air.node[j].group, PREF_BRIGHTNESS) != 56);
        assert(group_value(&air.node[j].group, PREF_THEME) != 19);
        sim_connect(&air, 1, j, true);
    }
    // All six can download concurrently, but none can serve the new
    // image until its own trial boot succeeds.
    for (unsigned j = 2; j < SEATS; ++j) discover_peer(j);
    for (unsigned t = 0; t < 250; ++t) step(true);
    for (unsigned j = 2; j < SEATS; ++j) approve_peer(j);
    for (unsigned j = 2; j < SEATS; ++j) until_ready(j);
    for (unsigned j = 1; j < SEATS; ++j) {
        device_t *d = &devices[j];
        assert(d->active == 1 && d->confirms == 1);
        assert(boot(d, false, true, true, true));
        sim_boot(&air.node[j]);
        bind_peer(j);
        tracker_group_t *g = &air.node[j].group;
        assert(g->saved.id == 1234 && group_value(g, PREF_BRIGHTNESS) == 56);
        assert(group_value(g, PREF_THEME) == 19);
    }
    // Ordinary group reconciliation continues after reboot without any offers.
    for (unsigned t = 0; t < 1500; ++t) step(true);
    assert(!air.node[0].on && dropped && duplicated);
    for (unsigned j = 1; j < SEATS; ++j) {
        device_t *d = &devices[j];
        assert(d->begins == 1 && d->selections == 1 && d->confirms == 1);
        assert(d->f.healthy && d->saved.phase == FW_IDLE && !d->f.writing);
        assert(d->saved.accepted == fw_version(&update.m));
    }
    printf("%u members, v%u to v%u. A left after B confirmed. "
           "All %u recipients kept settings and installed once. "
           "%u frames dropped, %u duplicated.\n",
           SEATS, (unsigned)fw_version(&base.m), (unsigned)fw_version(&update.m),
           SEATS - 1, dropped, duplicated);
}

static void concurrent(void)
{
    table(false);
    sim_connect(&air, 0, 2, true);
    sim_connect(&air, 1, 2, true);
    request_peer(1);
    request_peer(2);
    // Both pull from A. A bounded response queue must give each turns,
    // and broadcasts addressed to the other recipient cannot advance us.
    for (unsigned t = 0; t < 300000 &&
             (devices[1].saved.phase != FW_READY || devices[2].saved.phase != FW_READY); ++t)
        step(true);
    for (unsigned j = 1; j <= 2; ++j) {
        assert(devices[j].saved.phase == FW_READY && devices[j].begins == 1);
        assert(!memcmp(slot(&devices[j], false)->image, update.image, update.len));
    }
    puts("Two simultaneous recipients completed under loss and duplicate delivery.");
}

static void switch_source(void)
{
    table(true);
    until_partial();
    sim_off(&air.node[0]);
    sim_connect(&air, 1, 2, true);
    for (unsigned j = 0; j < 500; ++j) step(false);
    assert(devices[1].begins == 1 && devices[1].aborts == 1 && !devices[1].open);
    until_ready(1); // explicit new check and fresh approval for the other member
    assert(devices[1].begins == 2);

    table(false);
    until_partial();
    fw_peer_reset(&devices[1].peer);
    assert(devices[1].aborts == 1 && !devices[1].open);
    assert(group_forget(&air.node[1].group));
    assert(group_create(&air.node[1].group, 1235, "Table"));
    for (unsigned j = 0; j < 1000; ++j) step(false);
    assert(devices[1].begins == 1);
    puts("A different source required fresh approval. Changing groups cancelled staging.");
}

#include "fw_manual_cases.inc"
#include "fw_https_cases.inc"

int main(int argc, char **argv)
{
    if (argc == 8) {
        https_case(argv);
        return 0;
    }
#ifdef FW_REAL_ASSETS
    if (argc != 5) {
        fprintf(stderr, "Usage: %s BASE.manifest BASE.bin NEW.manifest NEW.bin\n", argv[0]);
        return 2;
    }
    asset(&base, argv[1], argv[2]);
    asset(&update, argv[3], argv[4]);
#else
    (void)argc;
    (void)argv;
    fixture(&base, v1);
    fixture(&update, v2);
    reject();
#endif
    recover_sealed();
    rollback_cases();
    manual_cases();
    authenticated_peer_packets();
    manual_peer_packets();
    memory_source();
    cascade();
    switch_source();
    concurrent();
    full_table();
    return 0;
}
