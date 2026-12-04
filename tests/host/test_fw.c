#include "fw_peer.h"
#include "https_tls.h"
#include <stdlib.h>
#include "fw_fixtures.h"
#include "group_sim.h"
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

static bool boot(device_t *d, bool trial, bool good, bool power, bool safe)
{
    d->open = false; // volatile writer lost on power failure
    fw_io_t io = {
        .ctx = d, .capacity = CAP, .manifest = manifest, .read = read_slot, .inspect = inspect,
        .begin = begin, .write = append, .finish = finish, .abort = cancel, .seal = seal,
        .save = save, .select = select_next, .confirm = confirm, .rollback = rollback,
    };
    return fw_boot(&d->f, io, d->saved, trial, good, power, safe);
}

static void fresh(device_t *d, const slot_t *s)
{
    memset(d, 0, sizeof *d);
    d->slots[0] = *s;
    assert(boot(d, false, true, true, true));
    assert(d->f.healthy && d->saved.phase == FW_IDLE);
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
    uint8_t byte;
    assert(!fw_serve(&d->f, 0, &byte, 1));
    puts("Rejected wrong key, signature, board, project, version, descriptor, digest and length. "
         "Interrupted staging recovered; corrupt flash could neither activate nor serve.");
}
#endif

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
        assert(boot(d, false, true, true, true));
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
    assert(!d->saved.failed && d->saved.accepted == fw_version(&update.m));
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

static bool send(void *ctx, const uint8_t *bytes, size_t n)
{
    sim_node_t *node = ctx;
    return group_send(&node->group, FW_PEER_TOPIC, bytes, n);
}

static void receive(void *ctx, uint64_t from, uint16_t topic, const uint8_t *bytes, size_t n)
{
    sim_node_t *node = ctx;
    if (topic == FW_PEER_TOPIC)
        fw_peer_receive(&devices[node - air.node].peer, from, bytes, n);
}

static void bind_peer(unsigned index)
{
    sim_node_t *node = &air.node[index];
    device_t *d = devices + index;
    node->group.io.message = receive;
    fw_peer_init(&d->peer, &d->f, node->id, send, node);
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
}

static void table(bool second_source)
{
    members(3, second_source);
    sim_connect(&air, 0, 2, false);
    sim_connect(&air, 1, 2, false);
}

static void until_partial(void)
{
    for (unsigned t = 0; t < 500 && devices[1].f.offset < 3 * FW_CHUNK; ++t) step(false);
    assert(devices[1].f.writing && devices[1].f.offset >= 3 * FW_CHUNK);
}

static void until_ready(unsigned index)
{
    device_t *d = devices + index;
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
    // First source disappears. A bounded number of failed requests and
    // the repair window expire. No manifest or activation is committed.
    sim_off(&air.node[0]);
    unsigned before = air.node[1].sends;
    for (unsigned j = 0; j < 2100; ++j) step(false);
    assert(air.node[1].sends - before < 45); // includes normal group and firmware beacons
    assert(!devices[1].open && devices[1].aborts == 1 && devices[1].saved.phase == FW_IDLE);
    sim_boot(&air.node[0]);
    bind_peer(0);
    until_ready(1);
    assert(devices[1].begins == 2 && !devices[2].begins);
    sim_off(&air.node[0]); // A permanently leaves before C can hear B
    sim_connect(&air, 1, 2, true);
    until_ready(2);
    assert(devices[2].begins == 1 && dropped && duplicated);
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
    // Allow multiple offers after the reboot. No one starts another write.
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
    until_ready(1);
    assert(devices[1].begins == 1 && !devices[1].aborts);

    table(false);
    until_partial();
    fw_peer_reset(&devices[1].peer);
    assert(devices[1].aborts == 1 && !devices[1].open);
    assert(group_forget(&air.node[1].group));
    assert(group_create(&air.node[1].group, 1235, "Table"));
    for (unsigned j = 0; j < 1000; ++j) step(false);
    assert(devices[1].begins == 1);
    puts("Mid-image source replacement resumed without erasing. Changing groups cancelled staging.");
}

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
    rollback_cases();
    schedule_test();
    memory_source();
    cascade();
    switch_source();
    concurrent();
    full_table();
    return 0;
}
