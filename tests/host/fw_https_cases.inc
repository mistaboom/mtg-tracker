// Exercise the production HTTP parser, delivery arbitration, installer and
// peer protocol with the same simulated slots used by the offline tests.
static const char *scenario;
static fw_download_t download;

static bool scenario_is(const char *name)
{
    return !strcmp(scenario, name);
}

static bool online(void *ctx) { return true; }

static void peer_offer(device_t *d)
{
    uint8_t offer[1 + FW_MANIFEST] = {0x11};
    memcpy(offer + 1, update.m.bytes, FW_MANIFEST);
    fw_peer_receive(&d->peer, air.node[1].id, offer, sizeof offer);
}

static fw_result_t submit(void *ctx, const fw_delivery_t *msg)
{
    device_t *d = ctx;
    if (scenario_is("peer_first") && msg->manifest) peer_offer(d);
    // A handoff can arrive after the flash writer is already open.
    bool allowed = !(scenario_is("handoff") && msg->offset);
    fw_result_t r = fw_download_accept(&download, &d->f, allowed, msg);
    if (scenario_is("simultaneous")) {
        peer_offer(d);
        assert(!d->peer.downloading && d->begins == 1);
        fw_peer_reset(&d->peer); // group turnover cannot abort the HTTPS writer
    }
    return r;
}

static void schedule_test(void)
{
    device_t *d = devices;
    fresh(d, &base);
    fw_schedule_t s = {0};
    uint32_t now = UINT32_MAX - 200;
    assert(!fw_check_due(&s, now, &d->f, false));
    assert(fw_check_due(&s, now, &d->f, true));
    const unsigned delays[] = {60, 300, 1800, 21600, 60};
    for (unsigned j = 0; j < sizeof delays / sizeof *delays; ++j) {
        fw_checked(&s, now, HTTP_NETWORK, 17);
        now += delays[j] * 1000 + 17;
        assert(!fw_check_due(&s, now - 1, &d->f, true));
        assert(!fw_check_due(&s, now, &d->f, false));
        assert(fw_check_due(&s, now, &d->f, true));
    }
    fw_checked(&s, now, HTTP_EMPTY, 0);
    assert(!s.retries && s.delay == 21600000);
    fw_checked(&s, now, HTTP_CURRENT, 0);
    assert(!s.retries && s.delay == 21600000);
    d->f.record.failed = 42;
    assert(fw_download_floor(&d->f) == 42);
    d->f.record.failed = 0;
    s = (fw_schedule_t){0};
    assert(fw_offer(&d->f, &update.m));
    assert(!fw_check_due(&s, now, &d->f, true));
    fw_cancel(&d->f);
    assert(stream(d, &update.m, update.image, update.len));
    assert(!fw_check_due(&s, now, &d->f, true));
    assert(fw_choose(&d->f, false, true));
    assert(!fw_check_due(&s, now, &d->f, true));
}

static void https_case(char **argv)
{
    scenario = argv[1];
    asset(&base, argv[4], argv[5]);
    asset(&update, argv[6], argv[7]);
    table(false);
    device_t *a = devices;
    fresh(a, &base);
    bind_peer(0);
    fw_sink_t sink = {.ctx = a, .active = online, .submit = submit};
    fw_result_t r = fw_http_fetch(fixture_tls(argv[2], atoi(argv[3])), sink, fw_download_floor(&a->f));
    fw_download_end(&download, &a->f);
    assert(!a->selections && !a->confirms && a->begins <= 1);
    if (scenario_is("peer_first")) {
        assert(r == HTTP_BUSY && a->open && a->peer.downloading && !a->aborts);
        fw_peer_reset(&a->peer);
        assert(a->aborts == 1);
        return;
    }
    assert(!a->open && !a->f.writing);
    if (scenario_is("success") || scenario_is("chunked") || scenario_is("simultaneous")) {
        assert(r == HTTP_STAGED && a->saved.phase == FW_READY && a->begins == 1);
        assert(!fw_choose(&a->f, true, false));
        if (scenario_is("chunked")) {
            assert(fw_choose(&a->f, false, true));
            assert(boot(a, false, true, true, false) && !a->selections);
            assert(boot(a, false, true, true, true));
        } else assert(fw_choose(&a->f, true, true));
        verify_trial(a);
        if (scenario_is("success")) {
            // No further HTTPS calls. Only confirmed running slots may serve.
            bind_peer(0);
            until_ready(1);
            assert(!devices[2].begins);
            sim_off(&air.node[0]);
            sim_connect(&air, 1, 2, true);
            until_ready(2);
            assert(devices[1].begins == 1 && devices[2].begins == 1 && dropped && duplicated);
            printf("HTTPS to A, offline A to B, A gone, B to C: %u bytes verified per device.\n",
                   (unsigned)update.len);
        }
        return;
    }
    assert(a->saved.phase == FW_IDLE && !fw_version(&slot(a, false)->m));
    if (scenario_is("empty") || scenario_is("empty_redirect")) assert(r == HTTP_EMPTY && !a->begins);
    else if (scenario_is("current")) assert(r == HTTP_CURRENT && !a->begins);
    else if (scenario_is("handoff")) assert(r == HTTP_CANCELLED && a->aborts == 1);
    else if (scenario_is("factory_image") || scenario_is("missing_asset"))
        assert(r == HTTP_PROTOCOL && a->aborts == 1 && !slot(a, false)->len);
    else if (scenario_is("factory_plan")) assert(r == HTTP_REJECTED && !a->begins);
    else if (scenario_is("wrong_board") || scenario_is("bad_signature") || scenario_is("wrong_version"))
        assert(r == HTTP_REJECTED && !a->begins);
    else if (scenario_is("corrupt") || scenario_is("wrong_descriptor"))
        assert(r == HTTP_REJECTED && a->aborts == 1);
    else assert(r == HTTP_NETWORK || r == HTTP_PROTOCOL);
    // No failed source may leave a reservation that prevents a fresh offer.
    peer_offer(a);
    assert(a->open && a->peer.downloading);
    fw_peer_reset(&a->peer);
}
