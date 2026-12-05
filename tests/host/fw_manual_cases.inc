// The real selection policy, two peer endpoints and signed flash installer.
// Control the order of network completions independently. mtg_https exercises
// the real HTTP parser, redirects and request counts against loopback TLS.
#include "fw_manual.h"
#include "fw_online.h"
#include "board_diagnostics.h"

static struct {
    unsigned checks, downloads;
    bool active, done;
    fw_result_t result;
    fw_manifest_t approved, reply;
} web;

void board_diagnostics_fw(diagnostic_source_t source, diagnostic_update_t status)
{
    (void)source;
    (void)status;
}

bool fw_online_start(unsigned permit, const fw_manifest_t *approved)
{
    assert(permit && !web.active);
    web.active = true;
    if (approved) {
        ++web.downloads;
        web.approved = *approved;
    } else ++web.checks;
    return true;
}

bool fw_online_busy(void) { return web.active; }

bool fw_online_tick(fw_install_t *f, unsigned permit, bool playing,
                    fw_result_t *result, fw_manifest_t *m)
{
    (void)f;
    (void)permit;
    (void)playing;
    // A completion may already be queued when the user leaves. Deliberately
    // return it unchanged to test the owner's independent cancellation gate.
    if (!web.active || !web.done) return false;
    web.active = web.done = false;
    *result = web.result;
    *m = web.reply;
    return true;
}

#ifndef FW_REAL_ASSETS
static fw_manual_t manual;
static fw_environment_t env;
static unsigned packets;
static bool linked, queue_full;

static bool direct_packet(void *ctx, const uint8_t *bytes, size_t n)
{
    device_t *sender = ctx, *other = devices + (sender == devices);
    ++packets;
    if (queue_full) return false;
    if (linked) fw_peer_receive(&other->peer, sender->peer.self, bytes, n);
    return true;
}

static void advance_manual(uint32_t elapsed)
{
    env.now += elapsed;
    fw_manual_tick(&manual, env);
    fw_peer_tick(&devices[1].peer, env.now);
}

static void complete_web(fw_result_t result, const fw_manifest_t *m)
{
    assert(web.active);
    web.done = true;
    web.result = result;
    if (m) web.reply = *m;
    advance_manual(1);
    assert(!web.active);
}

static void manual_setup(bool internet, bool nearby)
{
    assert(!web.active);
    memset(&web, 0, sizeof web);
    packets = 0;
    linked = true;
    queue_full = false;
    fresh(devices, &base);
    fresh(devices + 1, &update);
    for (unsigned j = 0; j < 2; ++j) {
        device_t *d = devices + j;
        d->running_reads = 0; // exclude boot verification
        fw_peer_init(&d->peer, &d->f, j + 1, direct_packet, d);
        fw_peer_seed(&d->peer, j + 1);
    }
    env = (fw_environment_t){.now = UINT32_MAX - 2500, .radio = true, .membership = 1,
                             .grouped = nearby, .permit = internet};
    fw_manual_init(&manual, &devices->f, &devices->peer, "1");
    advance_manual(0);
    assert(manual.view.verified && manual.view.state == UPDATE_IDLE);
}

static void metadata_only(void)
{
    assert(!web.downloads && !devices[1].running_reads);
    assert(!devices->begins && !devices->bytes_written && !devices->selections);
    assert(!devices->open && devices->saved.phase == FW_IDLE);
}

static update_identity_t web_offer(uint64_t ticket)
{
    assert(fw_manual_check(&manual, ticket, 200 + ticket));
    assert(!fw_manual_check(&manual, ticket + 1, 201 + ticket));
    complete_web(HTTP_FOUND, &v2);
    assert(manual.view.state == UPDATE_OFFER && manual.view.source == UPDATE_INTERNET);
    update_identity_t id = manual.view.candidate;
    assert(id.ticket == ticket && id.version == 2 && !memcmp(id.digest, v2.bytes + 48, 32));
    assert(!strcmp(manual.view.running, "1"));
    metadata_only();
    return id;
}

static void manual_consent(void)
{
    manual_setup(true, true);
    for (unsigned h = 0; h < 96; ++h) {
        env.permit = h % 2 ? h : 0;
        env.grouped = h % 3 != 0;
        ++env.membership;
        advance_manual(3600000);
    }
    assert(!packets && !web.checks && manual.view.state == UPDATE_IDLE);
    metadata_only();

    env.grouped = false;
    advance_manual(1);
    assert(fw_manual_check(&manual, 1, 201));
    fw_manual_leave(&manual, 1); // Back while GitHub is still responding
    assert(!fw_manual_check(&manual, 2, 202));
    complete_web(HTTP_FOUND, &v3);
    assert(manual.view.state == UPDATE_IDLE);
    update_identity_t old = web_offer(3);
    fw_manual_leave(&manual, 3); // Not now
    assert(manual.view.state == UPDATE_IDLE && !fw_manual_download(&manual, &old));
    update_identity_t id = web_offer(4);
    fw_manual_leave(&manual, 3);
    assert(!fw_manual_download(&manual, &old));
    update_identity_t changed = id;
    changed.digest[31] ^= 1;
    assert(!fw_manual_download(&manual, &changed));
    changed = id;
    ++changed.version;
    assert(!fw_manual_download(&manual, &changed));
    advance_manual(119999);
    assert(manual.view.state == UPDATE_OFFER);
    advance_manual(1);
    assert(manual.view.state == UPDATE_EXPIRED && !fw_manual_download(&manual, &id));
    metadata_only();
    id = web_offer(5);
    assert(fw_manual_download(&manual, &id));
    assert(!fw_manual_download(&manual, &id) && !fw_manual_check(&manual, 6, 206));
    assert(web.downloads == 1 && fw_same_image(&web.approved, &v2));
    fw_manual_leave(&manual, 5); // Back to play keeps the approved job
    assert(manual.view.state == UPDATE_DOWNLOADING);
    complete_web(HTTP_REJECTED, NULL); // pinned manifest changed before the binary
    advance_manual(24 * 3600000);
    assert(manual.view.state == UPDATE_FAILED && !fw_manual_download(&manual, &id));
    assert(web.checks == 4 && web.downloads == 1 && !devices->begins && !devices->bytes_written);
    puts("96 idle hours and reconnects: zero checks or packets. Back, decline, stale taps and "
         "expiry: zero downloads, peer reads, writer opens, image writes or selections.");
}

static void manual_internet(void)
{
    manual_setup(true, false);
    assert(fw_manual_check(&manual, 1, 101));
    advance_manual(65000); // the revoked network job still owns its buffers
    assert(!fw_manual_check(&manual, 2, 102));
    complete_web(HTTP_FOUND, &v3);
    assert(manual.view.state == UPDATE_RESULT && manual.view.internet == SOURCE_INTERRUPTED);
    metadata_only();

    update_identity_t id = web_offer(3);
    assert(fw_manual_download(&manual, &id));
    assert(web.downloads == 1 && fw_same_image(&web.approved, &update.m));
    fw_download_t writer = {0};
    fw_delivery_t msg = {.manifest = &update.m};
    fw_install_t *f = &devices->f;
    assert(fw_download_accept(&writer, f, &web.approved, &msg) == HTTP_OK_MORE);
    size_t half = update.len / 2;
    msg = (fw_delivery_t){.bytes = update.image, .len = half};
    assert(fw_download_accept(&writer, f, &web.approved, &msg) == HTTP_OK_MORE);
    advance_manual(40);
    assert(manual.view.state == UPDATE_DOWNLOADING && manual.view.busy);
    assert(manual.view.progress == (int)(100 * half / update.len));
    fw_manual_leave(&manual, id.ticket);
    msg = (fw_delivery_t){.bytes = update.image + half, .len = update.len - half, .offset = half};
    assert(fw_download_accept(&writer, f, &web.approved, &msg) == HTTP_STAGED);
    fw_download_end(&writer, f);
    complete_web(HTTP_STAGED, NULL);
    assert(manual.view.state == UPDATE_READY && manual.view.progress == 100);
    assert(!strcmp(manual.view.running, "1") && manual.view.candidate.version == 2);
    assert(devices->begins == 1 && devices->bytes_written == update.len && !devices->selections);
    assert(!fw_manual_check(&manual, 4, 104));
}

static void manual_results(void)
{
    manual_setup(true, true);
    linked = false;
    assert(fw_manual_check(&manual, 1, 101));
    complete_web(HTTP_FOUND, &v1);
    advance_manual(5000);
    assert(manual.view.state == UPDATE_RESULT && manual.view.internet == SOURCE_CURRENT &&
           manual.view.nearby == SOURCE_NO_PEERS);
    assert(fw_manual_check(&manual, 2, 102));
    linked = true;
    advance_manual(50);
    complete_web(HTTP_NETWORK, NULL);
    advance_manual(5000);
    assert(manual.view.state == UPDATE_OFFER && manual.view.source == UPDATE_NEARBY &&
           manual.view.nearby == SOURCE_NEWER && manual.view.internet == SOURCE_NETWORK);
    update_identity_t id = manual.view.candidate;
    ++env.membership; // same group ID after leaving and rejoining
    advance_manual(1);
    assert(!fw_manual_download(&manual, &id));
    metadata_only();

    manual_setup(false, true);
    env.playing = true;
    assert(fw_manual_check(&manual, 7, 107));
    advance_manual(5000);
    assert(manual.view.nearby == SOURCE_BUSY && !packets);
    env.playing = false;
    env.radio = false;
    advance_manual(1);
    assert(fw_manual_check(&manual, 8, 108));
    assert(manual.view.state == UPDATE_RESULT && !manual.view.radio);
    env.radio = true;
    advance_manual(5000);
    assert(!packets && !web.checks);
    metadata_only();

    // A saturated transmit queue never emitted a query. Keep attempts
    // bounded, report Busy, and require another deliberate check to retry.
    manual_setup(false, true);
    linked = false;
    assert(fw_manual_check(&manual, 1, 101));
    advance_manual(20);
    advance_manual(5000);
    assert(manual.view.nearby == SOURCE_NO_PEERS);
    queue_full = true;
    linked = true;
    packets = 0;
    assert(fw_manual_check(&manual, 2, 102));
    for (unsigned j = 0; j < 10; ++j) advance_manual(500);
    assert(manual.view.state == UPDATE_RESULT && manual.view.nearby == SOURCE_BUSY && packets == 5);
    queue_full = false;
    advance_manual(60000);
    assert(packets == 5 && manual.view.nearby == SOURCE_BUSY);
    assert(fw_manual_check(&manual, 3, 103));
    advance_manual(20);
    advance_manual(5000);
    assert(manual.view.state == UPDATE_OFFER && manual.view.source == UPDATE_NEARBY);
    fw_manual_leave(&manual, 3);
    metadata_only();

    // A timed-out internet result must not displace a valid nearby answer.
    manual_setup(true, true);
    assert(fw_manual_check(&manual, 9, 109));
    advance_manual(20);
    advance_manual(65000);
    assert(manual.view.draining && manual.view.state == UPDATE_CHECKING);
    complete_web(HTTP_FOUND, &v3);
    assert(manual.view.state == UPDATE_OFFER && manual.view.source == UPDATE_NEARBY);
    assert(manual.view.candidate.version == 2 && manual.view.internet == SOURCE_INTERRUPTED);
    fw_manual_leave(&manual, 9);
    metadata_only();

    manual_setup(true, false);
    assert(fw_manual_check(&manual, 3, 103));
    complete_web(HTTP_FOUND, &wrong_key);
    assert(manual.view.internet == SOURCE_REJECTED && manual.view.nearby == SOURCE_NO_GROUP);
    assert(manual.view.state != UPDATE_OFFER);
    devices->f.record.failed = 2;
    assert(fw_manual_check(&manual, 4, 104));
    complete_web(HTTP_FOUND, &v2);
    assert(manual.view.state != UPDATE_OFFER);
    metadata_only();

    devices->f.healthy = false;
    fw_manual_init(&manual, &devices->f, &devices->peer, "1");
    advance_manual(1);
    assert(manual.view.state == UPDATE_DISABLED && !manual.view.verified);
    assert(!strcmp(manual.view.running, "1") && !fw_manual_check(&manual, 5, 105));
    metadata_only();
}

static void manual_races(void)
{
    // v2 and wrong_descriptor are both valid signed v2 manifests with
    // different digests. Neither may win an arrival race.
    const fw_manifest_t *github[] = {&v1, &v2, &v3, &wrong_descriptor, &v2_resigned};
    for (unsigned i = 0; i < sizeof github / sizeof github[0]; ++i) for (unsigned first = 0; first < 2; ++first) {
        manual_setup(true, true);
        assert(fw_manual_check(&manual, 1, 101));
        assert(web.active && devices->peer.found); // both checks started
        if (first) complete_web(HTTP_FOUND, github[i]);
        advance_manual(30); // exchange metadata with a verified v2 peer
        assert(manual.view.state == UPDATE_CHECKING);
        assert(!fw_manual_download(&manual, &manual.view.candidate));
        advance_manual(5000); // peer window crosses the uint32 tick wrap
        if (!first) {
            assert(manual.view.state == UPDATE_CHECKING);
            complete_web(HTTP_FOUND, github[i]);
        }
        assert(manual.view.nearby_version == 2);
        assert(manual.view.internet_version == (i ? fw_version(github[i]) : 0));
        if (i == 3) {
            assert(manual.view.state == UPDATE_FAILED);
            assert(!fw_manual_download(&manual, &manual.view.candidate));
        } else {
            assert(manual.view.state == UPDATE_OFFER);
            assert(manual.view.source == (i ? UPDATE_INTERNET : UPDATE_NEARBY));
            assert(manual.view.candidate.version == (i == 2 ? 3 : 2));
        }
        metadata_only();
    }
}

static void manual_offline(void)
{
    device_t *d = devices;
    enum { SUCCESS, LEAVE_GROUP, CORRUPT };
    for (unsigned scenario = SUCCESS; scenario <= CORRUPT; ++scenario) {
        manual_setup(false, true);
        assert(fw_manual_check(&manual, 1, 101));
        advance_manual(20);
        advance_manual(5000);
        assert(!web.checks && manual.view.state == UPDATE_OFFER &&
               manual.view.internet == SOURCE_OFFLINE && manual.view.source == UPDATE_NEARBY);
        metadata_only();
        update_identity_t id = manual.view.candidate;
        assert(fw_manual_download(&manual, &id));
        fw_manual_leave(&manual, 1);
        unsigned before = packets;
        env.handoff = true;
        advance_manual(1000);
        env.handoff = false;
        env.playing = true;
        advance_manual(1000);
        env.playing = false;
        assert(packets == before && !d->bytes_written);
        for (unsigned j = 0; j < 6; ++j) advance_manual(20);
        assert(manual.view.state == UPDATE_DOWNLOADING && manual.view.busy);
        assert(manual.view.progress > 0 && manual.view.progress < 100);
        assert(!strcmp(manual.view.running, "1") && d->begins == 1 && !d->selections);
        if (scenario == LEAVE_GROUP) {
            ++env.membership;
            advance_manual(20);
            assert(!d->open && d->aborts == 1 && d->saved.phase == FW_IDLE);
            advance_manual(24 * 3600000);
            assert(d->begins == 1 && !fw_manual_download(&manual, &id));
            continue;
        }
        if (scenario == CORRUPT) slot(d, false)->image[0] ^= 1;
        for (unsigned j = 0; j < 100 && manual.view.state == UPDATE_DOWNLOADING; ++j) advance_manual(20);
        if (scenario == CORRUPT) {
            assert(manual.view.state == UPDATE_FAILED && manual.view.verification_failed);
            assert(manual.view.nearby == SOURCE_REJECTED && !d->selections && d->saved.phase == FW_IDLE);
            assert(fw_manual_check(&manual, 2, 102) && !manual.view.verification_failed);
            continue;
        }
        env.radio = false;
        advance_manual(20);
        assert(manual.view.state == UPDATE_READY && manual.view.progress == 100);
        assert(!fw_manual_check(&manual, 2, 102) && !d->selections && d->bytes_written == update.len);
        assert(fw_choose(&d->f, false, true));
        assert(boot(d, false, true, false, true));
        fw_manual_init(&manual, &d->f, &d->peer, "1");
        advance_manual(20);
        assert(manual.view.state == UPDATE_DEFERRED && !manual.view.radio && !d->selections);
        assert(manual.view.candidate.version == 2 && !strcmp(manual.view.running, "1"));
        assert(!fw_manual_check(&manual, 3, 103) && !fw_restart_deferred(&d->f, false));
        d->fail_select = true;
        assert(!fw_restart_deferred(&d->f, true) && d->saved.phase == FW_DEFERRED);
        d->fail_select = false;
        assert(fw_restart_deferred(&d->f, true));
        verify_trial(d);
    }
}
#endif

static void manual_cases(void)
{
#ifndef FW_REAL_ASSETS
    manual_consent();
    manual_internet();
    manual_results();
    manual_races();
    manual_offline();
    puts("Manual source arbitration, stale completion, group turnover and offline restart passed.");
#endif
}
