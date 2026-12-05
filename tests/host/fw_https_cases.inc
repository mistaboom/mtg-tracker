// Exercise the production HTTP parser, delivery arbitration, installer and
// peer protocol with the same simulated slots used by the offline tests.
static const char *scenario;
static fw_download_t download;

static bool scenario_is(const char *name)
{
    return !strcmp(scenario, name);
}

static bool online(void *ctx) { return true; }

static fw_manifest_t approved;

static fw_result_t submit(void *ctx, const fw_delivery_t *msg)
{
    device_t *d = ctx;
    // Model a competing owner that obtained the writer after discovery.
    if (scenario_is("peer_first") && msg->manifest) assert(fw_offer(&d->f, &update.m));
    bool handoff = scenario_is("handoff") && msg->offset;
    fw_result_t r = fw_download_accept(&download, &d->f, handoff ? NULL : &approved, msg);
    if (scenario_is("simultaneous")) {
        assert(!fw_offer(&d->f, &update.m) && d->begins == 1);
        fw_peer_reset(&d->peer); // group turnover cannot abort the HTTPS writer
    }
    return r;
}

static unsigned dates;

static void observe_date(const char *date)
{
    assert(strlen(date) == 29 && !strcmp(date + 25, " GMT"));
    ++dates;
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
    fw_tls_t tls = fixture_tls(argv[2], atoi(argv[3]));
    tls.date = observe_date;
    fw_manifest_t found;
    // Discovery has no delivery callback. The server also checks the exact
    // sequence of paths and fails the decline case on any binary request.
    fw_result_t r = fw_http_fetch(tls, (fw_sink_t){.active = online}, NULL, &found);
    assert(!a->begins && !a->bytes_written && !slot(a, false)->len && !a->open && !a->selections);
    assert(a->saved.phase == FW_IDLE);
    if (scenario_is("success")) assert(dates == 3);
    if (scenario_is("empty_redirect")) assert(!dates);
    if (r == HTTP_FOUND) {
        if (!fw_eligible(&a->f, &found)) {
            r = fw_authentic(&found, CAP) && fw_same_image(&found, &base.m) ?
                HTTP_CURRENT : HTTP_REJECTED;
        } else {
            if (scenario_is("decline")) {
                puts("Declined signed HTTPS offer. Zero writer opens, bytes written or boot selections.");
                return;
            }
            approved = found;
            r = fw_http_fetch(tls, sink, &approved, NULL);
        }
    }
    if (scenario_is("success")) assert(dates == 7);
    fw_download_end(&download, &a->f);
    assert(!a->selections && !a->confirms && a->begins <= 1);
    if (scenario_is("peer_first")) {
        assert(r == HTTP_BUSY && a->open && !a->aborts);
        fw_cancel(&a->f);
        assert(a->aborts == 1);
        return;
    }
    assert(!a->open && !a->f.writing);
    if (scenario_is("success") || scenario_is("chunked") || scenario_is("simultaneous")) {
        assert(r == HTTP_STAGED && a->saved.phase == FW_READY && a->begins == 1);
        assert(a->bytes_written == update.len);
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
    else if (scenario_is("factory_plan") || scenario_is("replaced_image") ||
             scenario_is("replaced_signature")) assert(r == HTTP_REJECTED && !a->begins);
    else if (scenario_is("wrong_board") || scenario_is("bad_signature") || scenario_is("wrong_version"))
        assert(r == HTTP_REJECTED && !a->begins);
    else if (scenario_is("corrupt") || scenario_is("wrong_descriptor"))
        assert(r == HTTP_REJECTED && a->aborts == 1);
    else assert(r == HTTP_NETWORK || r == HTTP_PROTOCOL);
    // No failed source may leave a reservation that prevents a fresh offer.
    assert(fw_offer(&a->f, &update.m));
    fw_cancel(&a->f);
}
