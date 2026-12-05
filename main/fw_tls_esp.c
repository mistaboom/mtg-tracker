#include "fw_tls_esp.h"
#include "board_preference_clock.h"
#include "esp_crt_bundle.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <arpa/inet.h>
#include <netdb.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>

#if !defined(MBEDTLS_HAVE_TIME_DATE) || !defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL)
#error "Tracker HTTPS requires mbedTLS certificate date checks and the full IDF CA bundle"
#endif
#if defined(CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY) || defined(CONFIG_MBEDTLS_ALLOW_WEAK_CERTIFICATE_VERIFICATION)
#error "Insecure TLS settings are incompatible with tracker HTTPS"
#endif

// A retained RTC or a build timestamp alone cannot establish freshness.
// Measure age with uptime so setting wall time cannot extend the interval.
// SNTP supplies time only. The installer independently authenticates releases.
static atomic_uint synced;

static unsigned uptime_seconds(void)
{
    return (unsigned)(esp_timer_get_time() / 1000000) + 1; // zero means no sample
}

static void time_sample(struct timeval *tv)
{
    (void)tv;
    atomic_store(&synced, uptime_seconds());
}

bool fw_time_ready(void)
{
    unsigned sample = atomic_load(&synced);
    time_t now = time(NULL);
    return sample && uptime_seconds() - sample < 24 * 3600 &&
           now >= 1767225600LL && now < 4102444800LL; // 2026 through 2099 UTC
}

static bool polling;

bool fw_time_begin(void)
{
    if (fw_time_ready()) return true;

    // Resolve on the network worker first. IDF 5.5's lwIP SNTP stop
    // cancels timers but cannot retract a pending DNS callback. Give it a
    // numeric address so a late lookup cannot outlive the UDP client.
    static char server[INET_ADDRSTRLEN];
    const struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM};
    struct addrinfo *addresses;
    if (getaddrinfo("time.cloudflare.com", NULL, &hints, &addresses)) return false;
    const struct sockaddr_in *addr = (const struct sockaddr_in *)addresses->ai_addr;
    bool resolved = inet_ntop(AF_INET, &addr->sin_addr, server, sizeof server) != NULL;
    freeaddrinfo(addresses);
    if (!resolved) return false;

    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(server);
    cfg.wait_for_sync = false;
    cfg.sync_cb = time_sample;
    polling = esp_netif_sntp_init(&cfg) == ESP_OK;
    return polling;
}

void fw_time_end(void)
{
    if (polling) esp_netif_sntp_deinit();
    polling = false;
}

static void close_tls(void *ctx)
{
    esp_tls_t **conn = ctx;
    if (*conn) esp_tls_conn_destroy(*conn);
    *conn = NULL;
}

// Deadline applies even to a trickling TLS record. The initial DNS lookup
// also has lwIP's own resolver retry limit and runs only on the network task.
enum { TIMEOUT_MS = 10000 };

static bool retry(int64_t start)
{
    vTaskDelay(pdMS_TO_TICKS(10));
    return esp_timer_get_time() - start < TIMEOUT_MS * 1000;
}

static bool open_tls(void *ctx, const char *host)
{
    esp_tls_t **conn = ctx;
    close_tls(ctx);
    if (!fw_time_ready()) return false;
    *conn = esp_tls_init();
    if (!*conn) return false;

    // Each hop starts a fresh handshake. ESP-TLS uses host for both SNI and
    // certificate name verification when common_name is NULL.
    const esp_tls_cfg_t cfg = {
        .crt_bundle_attach = esp_crt_bundle_attach,
        .skip_common_name = false,
        .addr_family = ESP_TLS_AF_INET,
        .non_block = true,
        .timeout_ms = TIMEOUT_MS,
    };
    int64_t start = esp_timer_get_time();
    int result;
    do {
        result = esp_tls_conn_new_async(host, strlen(host), 443, &cfg, *conn);
    } while (result == 0 && retry(start));
    if (result == 1 && fw_time_ready()) return true;
    close_tls(ctx);
    return false;
}

static bool pending(int result)
{
    return result == ESP_TLS_ERR_SSL_WANT_READ || result == ESP_TLS_ERR_SSL_WANT_WRITE;
}

static int write_tls(void *ctx, const uint8_t *data, size_t n)
{
    esp_tls_t *conn = *(esp_tls_t **)ctx;
    int64_t start = esp_timer_get_time();
    int result;
    do {
        result = esp_tls_conn_write(conn, data, n);
    } while (pending(result) && retry(start));
    return result;
}

static int read_tls(void *ctx, uint8_t *data, size_t n)
{
    esp_tls_t *conn = *(esp_tls_t **)ctx;
    int64_t start = esp_timer_get_time();
    int result;
    do {
        result = esp_tls_conn_read(conn, data, n);
    } while (pending(result) && retry(start));
    return result;
}

static void authenticated_date(const char *date)
{
    if (fw_time_ready()) board_preference_date(date);
}

fw_tls_t fw_tls_esp(void)
{
    static esp_tls_t *conn;
    return (fw_tls_t){.ctx = &conn, .open = open_tls, .write = write_tls,
                      .read = read_tls, .close = close_tls, .date = authenticated_date};
}
