#include "fw_http.h"
#include "http_parser.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define ORIGIN "github.com"
#define RELEASES "/mistaboom/mtg-tracker/releases"
#define ROOT "https://" ORIGIN
enum { URL_LIMIT = 4096, REDIRECTS = 3, BATCH = 10 * FW_CHUNK };

// Use IDF's streaming HTTP/1 parser on both targets. Retain only the
// Location, two encoding headers and an optional Date. Other headers can be large.
typedef struct {
    fw_tls_t tls;
    fw_sink_t sink;
    fw_manifest_t manifest;
    uint8_t input[2048], pending[BATCH];
    char location[URL_LIMIT], field[40], encoding[32], date[30];
    bool seen_date, bad_date;
    size_t field_len, value_len, buffered;
    bool in_value, seen_location, transfer, encoded, discovery, binary, complete;
    uint32_t expected, received;
    unsigned status;
    fw_result_t result;
} fetch_t;

static bool finish_header(fetch_t *f)
{
    if (!strcasecmp(f->field, "Date")) {
        if (f->seen_date || f->value_len != sizeof(f->date) - 1) f->bad_date = true;
        f->seen_date = true;
    } else if (!strcasecmp(f->field, "Location")) {
        if (f->seen_location || !f->value_len) return false;
        f->seen_location = true;
    } else if (!strcasecmp(f->field, "Transfer-Encoding")) {
        if (f->transfer || strcasecmp(f->encoding, "chunked")) return false;
        f->transfer = true;
    } else if (!strcasecmp(f->field, "Content-Encoding")) {
        if (f->encoded || strcasecmp(f->encoding, "identity")) return false;
        f->encoded = true;
    } else if (!strcasecmp(f->field, "Content-Range")) return false;
    return true;
}

static int field(http_parser *p, const char *s, size_t n)
{
    fetch_t *f = p->data;
    if (p->flags & F_TRAILING) return -1;
    if (f->in_value) {
        if (!finish_header(f)) return -1;
        f->field_len = f->value_len = 0;
        f->in_value = false;
    }
    if (memchr(s, 0, n)) return -1;
    if (n >= sizeof f->field - f->field_len) {
        // Longer than every relevant name. Ignore all its fragments.
        f->field_len = sizeof f->field;
        f->field[0] = 0;
        return 0;
    }
    memcpy(f->field + f->field_len, s, n);
    f->field_len += n;
    f->field[f->field_len] = 0;
    return 0;
}

static int value(http_parser *p, const char *s, size_t n)
{
    fetch_t *f = p->data;
    f->in_value = true;
    // A malformed or duplicated Date can only disqualify the clock sample.
    if (!strcasecmp(f->field, "Date")) {
        if (!f->bad_date && n < sizeof(f->date) - f->value_len && !memchr(s, 0, n)) {
            memcpy(f->date + f->value_len, s, n);
            f->value_len += n;
            f->date[f->value_len] = 0;
        } else f->bad_date = true;
        return 0;
    }
    bool location = !strcasecmp(f->field, "Location");
    if (!location && strcasecmp(f->field, "Transfer-Encoding") &&
        strcasecmp(f->field, "Content-Encoding")) return 0;
    char *dst = location ? f->location : f->encoding;
    size_t cap = location ? sizeof f->location : sizeof f->encoding;
    if (n >= cap - f->value_len || memchr(s, 0, n)) return -1;
    memcpy(dst + f->value_len, s, n);
    f->value_len += n;
    dst[f->value_len] = 0;
    return 0;
}

static int headers(http_parser *p)
{
    fetch_t *f = p->data;
    if (!finish_header(f) || p->upgrade) return -1;
    f->status = p->status_code;
    if (f->tls.date && f->seen_date && !f->bad_date) f->tls.date(f->date);
    if (f->discovery || f->status != 200) {
        // Never parse release HTML, an error page or a redirect body.
        http_parser_pause(p, 1);
        return 0;
    }
    bool length = (p->flags & F_CONTENTLENGTH) != 0;
    if (length == f->transfer || f->transfer != !!(p->flags & F_CHUNKED) ||
        (length && p->content_length != f->expected)) return -1;
    return 0;
}

static fw_result_t flush(fetch_t *f)
{
    if (!f->sink.active(f->sink.ctx)) return HTTP_CANCELLED;
    fw_delivery_t msg = {.bytes = f->pending, .len = f->buffered,
                         .offset = f->received - f->buffered};
    f->buffered = 0;
    return f->sink.submit(f->sink.ctx, &msg);
}

static int body(http_parser *p, const char *s, size_t n)
{
    fetch_t *f = p->data;
    if (n > f->expected - f->received) return -1;
    if (!f->binary) {
        memcpy(f->manifest.bytes + f->received, s, n);
        f->received += n;
        return 0;
    }
    // Hold the last batch until the parser proves the exact message end,
    // including the zero chunk and final CRLF for chunked transfers.
    while (n) {
        if (f->buffered == BATCH) {
            f->result = flush(f);
            if (f->result != HTTP_OK_MORE) return -1;
        }
        size_t take = BATCH - f->buffered;
        if (take > n) take = n;
        memcpy(f->pending + f->buffered, s, take);
        f->received += take;
        f->buffered += take;
        n -= take;
        s += take;
    }
    return 0;
}

static int complete(http_parser *p)
{
    fetch_t *f = p->data;
    f->complete = true;
    http_parser_pause(p, 1);
    return 0;
}

static bool send_text(fetch_t *f, const char *s)
{
    size_t n = strlen(s);
    while (n && f->sink.active(f->sink.ctx)) {
        int sent = f->tls.write(f->tls.ctx, (const uint8_t *)s, n);
        if (sent <= 0 || (size_t)sent > n) return false;
        s += sent;
        n -= sent;
    }
    return !n;
}

static fw_result_t request(fetch_t *f, const char *host, const char *path)
{
    static const http_parser_settings callbacks = {
        .on_header_field = field, .on_header_value = value, .on_headers_complete = headers,
        .on_body = body, .on_message_complete = complete,
    };
    if (!f->sink.active(f->sink.ctx)) return HTTP_CANCELLED;
    if (!f->tls.open(f->tls.ctx, host)) return HTTP_NETWORK;
    if (!send_text(f, "GET ") || !send_text(f, path) || !send_text(f, " HTTP/1.1\r\nHost: ") ||
        !send_text(f, host) || !send_text(f, "\r\nUser-Agent: MTG-Tracker\r\n"
            "Accept-Encoding: identity\r\nConnection: close\r\n\r\n")) return HTTP_NETWORK;

    // path can point into location. It is safe to reuse it after sending.
    f->field[0] = f->location[0] = 0;
    f->field_len = f->value_len = f->received = f->buffered = f->status = 0;
    f->seen_date = f->bad_date = false;
    f->in_value = f->seen_location = f->transfer = f->encoded = f->complete = false;
    f->result = HTTP_OK_MORE;
    http_parser parser = {0};
    http_parser_init(&parser, HTTP_RESPONSE);
    parser.data = f;
    while (f->sink.active(f->sink.ctx)) {
        int n = f->tls.read(f->tls.ctx, f->input, sizeof f->input);
        if (n <= 0) return HTTP_NETWORK;
        size_t used = http_parser_execute(&parser, &callbacks, (const char *)f->input, n);
        if (f->result != HTTP_OK_MORE) return f->result;
        if (HTTP_PARSER_ERRNO(&parser) == HPE_PAUSED) {
            if (f->discovery || f->status != 200) return HTTP_OK_MORE;
            return f->complete && used == (size_t)n && f->received == f->expected
                   ? HTTP_OK_MORE : HTTP_PROTOCOL;
        }
        if (HTTP_PARSER_ERRNO(&parser) != HPE_OK || used != (size_t)n) return HTTP_PROTOCOL;
    }
    return HTTP_CANCELLED;
}

static bool redirect(unsigned status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

static fw_result_t discover(fetch_t *f, uint32_t *version)
{
    f->discovery = true;
    fw_result_t result = request(f, ORIGIN, RELEASES "/latest");
    f->tls.close(f->tls.ctx);
    if (result != HTTP_OK_MORE) return result;
    if (f->status == 404) return HTTP_EMPTY;
    if (!redirect(f->status)) return HTTP_PROTOCOL;
    const char *s = f->location;
    if (!strncmp(s, ROOT, strlen(ROOT))) s += strlen(ROOT);
    if (!strcmp(s, RELEASES) || !strcmp(s, RELEASES "/")) return HTTP_EMPTY;
    static const char prefix[] = RELEASES "/tag/v";
    if (strncmp(s, prefix, sizeof prefix - 1)) return HTTP_PROTOCOL;
    s += sizeof prefix - 1;
    if (*s < '1' || *s > '9') return HTTP_PROTOCOL;
    uint32_t v = 0;
    for (; *s; ++s) {
        unsigned digit = (unsigned)(*s - '0');
        if (digit > 9 || v > (UINT32_MAX - digit) / 10) return HTTP_PROTOCOL;
        v = v * 10 + digit;
    }
    *version = v;
    return HTTP_OK_MORE;
}

// Compare the complete authority including the following slash. No userinfo,
// alternate ports, suffix matches, relative redirects or returns to /latest.
static const char *asset_host(const char *url, const char **path)
{
    static const char *const hosts[] = {
        "release-assets.githubusercontent.com", "objects.githubusercontent.com",
        "github-releases.githubusercontent.com",
    };
    if (strncmp(url, "https://", 8)) return NULL;
    url += 8;
    for (const char *p = url; *p; ++p)
        if (*p <= ' ' || *p >= 127 || *p == '#' || *p == '\\') return NULL;
    for (unsigned j = 0; j < sizeof hosts / sizeof hosts[0]; ++j) {
        size_t n = strlen(hosts[j]);
        if (!strncmp(url, hosts[j], n) && url[n] == '/' && url[n + 1] && url[n + 1] != '/') {
            *path = url + n;
            return hosts[j];
        }
    }
    return NULL;
}

static fw_result_t asset(fetch_t *f, uint32_t version, bool binary)
{
    f->discovery = false;
    f->binary = binary;
    f->expected = binary ? fw_length(&f->manifest) : FW_MANIFEST;
    char initial[128];
    int n = snprintf(initial, sizeof initial, RELEASES "/download/v%" PRIu32 "/tracker.%s",
                     version, binary ? "bin" : "manifest");
    if (n < 0 || (size_t)n >= sizeof initial) return HTTP_PROTOCOL;
    const char *host = ORIGIN, *path = initial;
    for (unsigned hop = 0; hop <= REDIRECTS; ++hop) {
        fw_result_t result = request(f, host, path);
        f->tls.close(f->tls.ctx);
        if (result != HTTP_OK_MORE) return result;
        if (f->status == 200) return binary ? flush(f) : HTTP_OK_MORE;
        if (!redirect(f->status) || !(host = asset_host(f->location, &path))) break;
    }
    return HTTP_PROTOCOL;
}

fw_result_t fw_http_fetch(fw_tls_t tls, fw_sink_t sink,
                          const fw_manifest_t *approved, fw_manifest_t *found)
{
    if (!sink.active || (approved ? !sink.submit : !found)) return HTTP_REJECTED;
    fetch_t *f = calloc(1, sizeof *f);
    if (!f) return HTTP_NETWORK;
    f->tls = tls;
    f->sink = sink;
    uint32_t version = approved ? fw_version(approved) : 0;
    fw_result_t result = approved ? HTTP_OK_MORE : discover(f, &version);
    if (result == HTTP_OK_MORE) result = asset(f, version, false);
    if (result == HTTP_OK_MORE && fw_version(&f->manifest) != version) result = HTTP_REJECTED;
    if (result == HTTP_OK_MORE && !sink.active(sink.ctx)) result = HTTP_CANCELLED;
    if (result == HTTP_OK_MORE && !approved) {
        *found = f->manifest;
        result = HTTP_FOUND;
    } else if (result == HTTP_OK_MORE) {
        fw_delivery_t offer = {.manifest = &f->manifest};
        result = sink.submit(sink.ctx, &offer);
        if (result == HTTP_OK_MORE) result = asset(f, version, true);
    }
    free(f);
    return result;
}
