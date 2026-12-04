// The approving tracker is the TLS client. Knowing the Join screen's fresh
// code authenticates both ends with mbedTLS EC-JPAKE. The radio header is
// public routing information only. It cannot unlock an invitation or grant.
#include "pair_link.h"
#include "mbedtls/hmac_drbg.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#endif

// MJ v1, kind, group, random attempt, joining device, approving device.
// DATA and ACK add a per-direction u16 sequence. Only DATA has payload.
// One unacknowledged fragment per direction provides the ordered byte
// streams TLS needs. Forging a transport ACK can only disrupt delivery.
enum {
    ASK = 1, DENY, DATA, ACK, STOP, HEADER = 36, PAYLOAD = 250 - HEADER - 2,
    RETRY_MS = 140, REQUEST_MS = 650, STALE_MS = 5000, EXPIRE_MS = 120000,
    RUNNING = 0, SUCCESS, FAILURE
};

typedef struct {
    atomic_uint len; // One producer writes when empty, one consumer clears.
    uint8_t bytes[PAYLOAD];
} fragment_t;

typedef struct pair_session {
    unsigned refs;
    atomic_bool cancelled;
    atomic_int outcome;
    fragment_t in, out;
    uint16_t rx, tx; // Owned by the radio task.
    bool final_sent;
    uint32_t final_at;
    // Below is private to TLS until it publishes the outcome.
    mbedtls_ssl_config config;
    mbedtls_ssl_context tls;
    mbedtls_hmac_drbg_context rng;
    bool client, configured;
    uint8_t context[HEADER + 8], seed[48];
    unsigned consumed, transferred;
    uint8_t gift[PAIR_GIFT_SIZE];
} session_t;

static void put64(uint8_t *b, uint64_t x)
{
    for (int i = 0; i < 8; ++i) b[i] = (uint8_t)(x >> (8 * i));
}

static uint64_t get64(const uint8_t *b)
{
    uint64_t x = 0;
    for (int i = 7; i >= 0; --i) x = (x << 8) | b[i];
    return x;
}

static void envelope(const pair_link_t *p, uint8_t *b, uint8_t kind)
{
    b[0] = 'M';
    b[1] = 'J';
    b[2] = 1;
    b[3] = kind;
    put64(b + 4, p->group);
    put64(b + 12, p->attempt);
    uint64_t peer = kind == DENY ? p->denied_peer : p->status.peer;
    put64(b + 20, p->host ? peer : p->device);
    put64(b + 28, kind == ASK ? 0 : p->host ? p->device : p->status.peer);
}

static void send_control(pair_link_t *p, uint8_t kind, uint16_t seq)
{
    uint8_t b[HEADER + 2];
    envelope(p, b, kind);
    b[HEADER] = (uint8_t)seq;
    b[HEADER + 1] = (uint8_t)(seq >> 8);
    p->io.send(p->io.ctx, b, kind == ACK ? sizeof(b) : HEADER);
}

static int tls_send(void *ctx, const uint8_t *data, size_t len)
{
    session_t *s = ctx;
    if (atomic_load(&s->out.len)) return MBEDTLS_ERR_SSL_WANT_WRITE;
    if (len > PAYLOAD) len = PAYLOAD;
    memcpy(s->out.bytes, data, len);
    atomic_store(&s->out.len, len);
    return (int)len;
}

static int tls_recv(void *ctx, uint8_t *data, size_t len)
{
    session_t *s = ctx;
    unsigned size = atomic_load(&s->in.len);
    if (!size) return MBEDTLS_ERR_SSL_WANT_READ;
    if (len > size - s->consumed) len = size - s->consumed;
    memcpy(data, s->in.bytes + s->consumed, len);
    s->consumed += len;
    if (s->consumed == size) {
        s->consumed = 0;
        atomic_store(&s->in.len, 0);
    }
    return (int)len;
}

static bool configure(session_t *s)
{
    // Domain-separate and bind the PAKE password to this attempt and both
    // roles. Relabelling either endpoint fails TLS Finished verification.
    uint8_t password[32];
    static const int suites[] = {MBEDTLS_TLS_ECJPAKE_WITH_AES_128_CCM_8, 0};
    bool ok = !mbedtls_hmac_drbg_seed_buf(&s->rng, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                                         s->seed, sizeof(s->seed)) &&
        !mbedtls_sha256(s->context, sizeof(s->context), password, 0) &&
        !mbedtls_ssl_config_defaults(&s->config, s->client ? MBEDTLS_SSL_IS_CLIENT : MBEDTLS_SSL_IS_SERVER,
                                     MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (ok) {
        mbedtls_ssl_conf_rng(&s->config, mbedtls_hmac_drbg_random, &s->rng);
        mbedtls_ssl_conf_min_tls_version(&s->config, MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_max_tls_version(&s->config, MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_ciphersuites(&s->config, suites);
        ok = !mbedtls_ssl_setup(&s->tls, &s->config) &&
             !mbedtls_ssl_set_hs_ecjpake_password(&s->tls, password, sizeof(password));
        if (ok) mbedtls_ssl_set_bio(&s->tls, s, tls_send, tls_recv, NULL);
    }
    mbedtls_platform_zeroize(s->context, sizeof(s->context));
    mbedtls_platform_zeroize(password, sizeof(password));
    mbedtls_platform_zeroize(s->seed, sizeof(s->seed));
    return ok;
}

static void pump(session_t *s)
{
    if (!s->configured) {
        s->configured = configure(s);
        if (!s->configured) {
            atomic_store(&s->outcome, FAILURE);
            return;
        }
    }
    int result;
    if (!mbedtls_ssl_is_handshake_over(&s->tls)) {
        result = mbedtls_ssl_handshake(&s->tls);
        if (!result) return;
    } else {
        uint8_t *data = s->gift + s->transferred;
        size_t len = sizeof(s->gift) - s->transferred;
        result = s->client ? mbedtls_ssl_write(&s->tls, data, len) :
                             mbedtls_ssl_read(&s->tls, data, len);
        if (result > 0) {
            s->transferred += result;
            if (s->transferred == sizeof(s->gift)) atomic_store(&s->outcome, SUCCESS);
            return;
        }
    }
    if (result != MBEDTLS_ERR_SSL_WANT_READ && result != MBEDTLS_ERR_SSL_WANT_WRITE)
        atomic_store(&s->outcome, FAILURE);
}

// Forget detaches immediately. A worker in a P-256 operation may finish
// that operation, but has no radio, store or UI callbacks to publish it.
static void release(session_t *s)
{
#ifdef ESP_PLATFORM
    // The session may be in PSRAM. Keep the read-modify-write lock in
    // internal RAM, where Xtensa supports native compare-and-set.
    static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    portENTER_CRITICAL(&lock);
#endif
    bool last = --s->refs == 0;
#ifdef ESP_PLATFORM
    portEXIT_CRITICAL(&lock);
#endif
    if (!last) return;
    mbedtls_ssl_free(&s->tls);
    mbedtls_ssl_config_free(&s->config);
    mbedtls_hmac_drbg_free(&s->rng);
    mbedtls_platform_zeroize(s, sizeof(*s));
    free(s);
}

#ifdef ESP_PLATFORM
// One low-priority worker per board, started lazily. Keep the expensive
// proof operations off LVGL and the stack out of scarce internal DMA RAM.
static QueueHandle_t jobs;
static void worker(void *unused)
{
    (void)unused;
    session_t *s;
    for (;;) {
        if (xQueueReceive(jobs, &s, portMAX_DELAY) != pdTRUE) continue;
        while (!atomic_load(&s->cancelled) && atomic_load(&s->outcome) == RUNNING) {
            pump(s);
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        release(s);
    }
}

static bool start_worker(session_t *s)
{
    if (!jobs) {
        jobs = xQueueCreate(1, sizeof(s));
        if (!jobs) return false;
        if (xTaskCreateWithCaps(worker, "join", 16384, NULL, 1, NULL,
                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
            vQueueDelete(jobs);
            jobs = NULL;
            return false;
        }
    }
    ++s->refs; // No other owner until the queue publishes this session.
    if (xQueueSend(jobs, &s, 0) == pdTRUE) return true;
    release(s);
    return false;
}
#endif

static void close_session(pair_link_t *p)
{
    if (!p->session) return;
    atomic_store(&p->session->cancelled, true);
    release(p->session);
    p->session = NULL;
}

static void status(pair_link_t *p, pair_state_t state, uint64_t peer)
{
    mbedtls_platform_zeroize(p->status.code, sizeof(p->status.code));
    p->status.state = state;
    p->status.peer = peer;
    ++p->status.generation;
    p->started_tx = false;
}

void pair_link_reset(pair_link_t *p)
{
    uint32_t generation = p->status.generation + 1;
    close_session(p);
    mbedtls_platform_zeroize(p, sizeof(*p));
    p->status.generation = generation;
}

void pair_link_host(pair_link_t *p, pair_io_t io, uint64_t device, uint64_t group)
{
    pair_link_reset(p);
    p->io = io;
    p->device = device;
    p->group = group;
    p->host = true;
    status(p, PAIR_TRUSTED, 0);
}

bool pair_link_join(pair_link_t *p, pair_io_t io, uint64_t device, uint64_t group, uint32_t now)
{
    pair_link_reset(p);
    p->io = io;
    p->device = device;
    p->group = group;
    p->now = p->started = now;
    uint32_t pin = 0;
    bool ok = device && group && io.send && io.adopt && io.random &&
        io.random(io.ctx, (uint8_t *)&p->attempt, sizeof(p->attempt)) && p->attempt;
    // Rejection sampling gives exactly uniform decimal codes, including
    // leading zeros. Fail closed if the entropy provider malfunctions.
    for (int i = 0; ok && i < 8; ++i) {
        if (!io.random(io.ctx, (uint8_t *)&pin, sizeof(pin))) break;
        if (pin >= UINT32_C(4200000000)) continue;
        status(p, PAIR_COMPARE, 0);
        for (int j = 7; j >= 0; --j, pin /= 10) p->status.code[j] = '0' + pin % 10;
        mbedtls_platform_zeroize(&pin, sizeof(pin));
        return true;
    }
    mbedtls_platform_zeroize(&pin, sizeof(pin));
    status(p, PAIR_FAILED, 0);
    return false;
}

static void finish(pair_link_t *p, pair_state_t state)
{
    close_session(p);
    status(p, p->host ? PAIR_TRUSTED : state, 0);
}

static bool begin(pair_link_t *p, const char *digits, const uint8_t *gift)
{
    session_t *s = calloc(1, sizeof(*s));
    p->session = s;
    if (!s) goto fail;
    s->refs = 1;
    atomic_init(&s->cancelled, false);
    atomic_init(&s->outcome, RUNNING);
    atomic_init(&s->in.len, 0);
    atomic_init(&s->out.len, 0);
    mbedtls_ssl_init(&s->tls);
    mbedtls_ssl_config_init(&s->config);
    mbedtls_hmac_drbg_init(&s->rng);
    s->client = p->host;
    envelope(p, s->context, DATA);
    memcpy(s->context + HEADER, digits, 8);
    if (gift) memcpy(s->gift, gift, sizeof(s->gift));
    if (!p->io.random(p->io.ctx, s->seed, sizeof(s->seed))) goto fail;
#ifdef ESP_PLATFORM
    if (!start_worker(s)) goto fail;
#endif
    status(p, PAIR_WAIT, p->status.peer);
    return true;
fail:
    finish(p, PAIR_FAILED);
    return false;
}

bool pair_link_decide(pair_link_t *p, uint32_t generation, const char *digits,
                      const uint8_t gift[PAIR_GIFT_SIZE])
{
    if (!p->host || p->status.state != PAIR_REQUEST || generation != p->status.generation)
        return false;
    if (!digits) {
        p->denied_peer = p->status.peer;
        send_control(p, DENY, 0);
        finish(p, PAIR_DENIED);
        return true;
    }
    if (!gift || strlen(digits) != 8 || strspn(digits, "0123456789") != 8) return false;
    return begin(p, digits, gift);
}

void pair_link_receive(pair_link_t *p, uint64_t from, const uint8_t *b, size_t n)
{
    if (!p->group || !from || from == p->device || !b || n < HEADER || n > 250 ||
        b[0] != 'M' || b[1] != 'J' || b[2] != 1 || get64(b + 4) != p->group) return;
    uint64_t attempt = get64(b + 12), joiner = get64(b + 20), host = get64(b + 28);
    uint8_t kind = b[3];
    if (!attempt) return;
    if (kind == ASK) {
        if (!p->host || n != HEADER || joiner != from || host) return;
        if (attempt == p->attempt) {
            if (p->status.peer == from) p->last_seen = p->now;
            if (p->denied_peer == from) send_control(p, DENY, 0);
        } else if (p->status.state == PAIR_TRUSTED) {
            p->denied_peer = 0;
            p->attempt = attempt;
            p->started = p->last_seen = p->now;
            status(p, PAIR_REQUEST, from);
        }
        return;
    }
    if (attempt != p->attempt || host != (p->host ? p->device : from) ||
        joiner != (p->host ? from : p->device)) return;
    if (kind == DENY && n == HEADER && !p->host && p->status.state == PAIR_COMPARE) {
        finish(p, PAIR_DENIED);
        return;
    }
    if (kind == STOP && n == HEADER && p->session && from == p->status.peer) {
        finish(p, PAIR_FAILED);
        return;
    }
    if (n < HEADER + 2) return;
    uint16_t seq = b[HEADER] | ((uint16_t)b[HEADER + 1] << 8);
    if (kind == DATA && n > HEADER + 2 && !seq && !p->host && p->status.state == PAIR_COMPARE) {
        // Consume the displayed code at the first attempt, even on failure.
        p->status.peer = from;
        if (!begin(p, p->status.code, NULL)) return;
    }
    session_t *s = p->session;
    if (!s || from != p->status.peer) return;
    if (kind == ACK && n == HEADER + 2 && seq == s->tx && p->started_tx) {
        ++s->tx;
        p->started_tx = false;
        atomic_store(&s->out.len, 0);
    } else if (kind == DATA && n > HEADER + 2) {
        if (seq == s->rx && !atomic_load(&s->in.len)) {
            memcpy(s->in.bytes, b + HEADER + 2, n - HEADER - 2);
            atomic_store(&s->in.len, n - HEADER - 2);
            ++s->rx;
        }
        if (s->rx && seq == s->rx - 1) send_control(p, ACK, seq);
    }
}

void pair_link_tick(pair_link_t *p, uint32_t now)
{
    p->now = now;
    if (p->status.state == PAIR_REQUEST && now - p->last_seen >= STALE_MS) {
        p->attempt = 0;
        finish(p, PAIR_FAILED);
    }
    if (p->status.state != PAIR_COMPARE && p->status.state != PAIR_REQUEST && !p->session) return;
    if (now - p->started >= EXPIRE_MS) {
        finish(p, PAIR_FAILED);
        return;
    }
    session_t *s = p->session;
    if (!s) {
        if (!p->host && (!p->started_tx || now - p->last_tx >= REQUEST_MS)) {
            p->last_tx = now;
            p->started_tx = true;
            send_control(p, ASK, 0);
        }
        return;
    }
#ifndef ESP_PLATFORM
    // Deterministic host simulator runs the identical TLS machine inline.
    if (atomic_load(&s->outcome) == RUNNING) pump(s);
#endif
    int outcome = atomic_load(&s->outcome);
    unsigned len = atomic_load(&s->out.len);
    // The new member can leave this channel before its last ACK arrives.
    // Bound the remaining retransmits so the approver can take another Join.
    if (p->host && outcome == SUCCESS && len) {
        if (!s->final_sent) {
            s->final_sent = true;
            s->final_at = now;
        } else if (now - s->final_at >= STALE_MS) {
            finish(p, PAIR_TRUSTED);
            return;
        }
    }
    if (outcome == FAILURE) {
        send_control(p, STOP, 0);
        finish(p, PAIR_FAILED);
    } else if (outcome == SUCCESS && !len) {
        // After adopting, this device may immediately change channels or
        // discard the session. Repeat its last ACK before that transition.
        if (!p->host && s->rx) send_control(p, ACK, s->rx - 1);
        bool ok = p->host || p->io.adopt(p->io.ctx, s->gift);
        finish(p, ok ? PAIR_TRUSTED : PAIR_FAILED);
    } else if (len && (!p->started_tx || now - p->last_tx >= RETRY_MS)) {
        uint8_t b[250];
        envelope(p, b, DATA);
        b[HEADER] = (uint8_t)s->tx;
        b[HEADER + 1] = (uint8_t)(s->tx >> 8);
        memcpy(b + HEADER + 2, s->out.bytes, len);
        p->last_tx = now;
        p->started_tx = true;
        p->io.send(p->io.ctx, b, HEADER + 2 + len);
    }
}
