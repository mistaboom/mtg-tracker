#pragma once
#include "fw_install.h"

// A connection is always to the named HTTPS origin, with peer authentication.
// The loopback adapter exists only in the native test target.
typedef struct {
    void *ctx;
    bool (*open)(void *, const char *host);
    int (*write)(void *, const uint8_t *, size_t);
    int (*read)(void *, uint8_t *, size_t);
    void (*close)(void *);
} fw_tls_t;

typedef enum {
    HTTP_OK_MORE, HTTP_EMPTY, HTTP_CURRENT, HTTP_CLOCK, HTTP_NETWORK, HTTP_PROTOCOL,
    HTTP_REJECTED, HTTP_BUSY, HTTP_CANCELLED, HTTP_STAGED
} fw_result_t;

// Synchronous delivery provides backpressure. Pointers are borrowed only
// until submit returns. A manifest must be accepted before fetching the app.
typedef struct {
    const fw_manifest_t *manifest;
    const uint8_t *bytes;
    uint32_t offset;
    size_t len;
} fw_delivery_t;
typedef struct {
    void *ctx;
    bool (*active)(void *);
    fw_result_t (*submit)(void *, const fw_delivery_t *);
} fw_sink_t;
fw_result_t fw_http_fetch(fw_tls_t tls, fw_sink_t sink, uint32_t floor);

// Only the installer owner calls these, serialized with peer receive/tick.
// End every attempt, including a cancelled discovery that lost to a peer.
typedef struct { bool owns_writer; } fw_download_t;
fw_result_t fw_download_accept(fw_download_t *, fw_install_t *, bool allowed, const fw_delivery_t *);
void fw_download_end(fw_download_t *, fw_install_t *);
uint32_t fw_download_floor(const fw_install_t *);

typedef struct {
    uint32_t last, delay;
    unsigned retries;
} fw_schedule_t;
bool fw_check_due(const fw_schedule_t *, uint32_t now, const fw_install_t *, bool online_and_idle);
void fw_checked(fw_schedule_t *, uint32_t now, fw_result_t, uint32_t jitter);
