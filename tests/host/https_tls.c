#include "https_tls.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include <stdio.h>

typedef struct {
    const char *ca_path;
    char port[12];
    bool initialized;
    mbedtls_net_context net;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config cfg;
    mbedtls_x509_crt ca;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context rng;
} client_t;

static void disconnect_tls(void *ctx)
{
    client_t *c = ctx;
    if (!c->initialized) return;
    c->initialized = false;
    mbedtls_net_free(&c->net);
    mbedtls_ssl_free(&c->ssl);
    mbedtls_ssl_config_free(&c->cfg);
    mbedtls_x509_crt_free(&c->ca);
    mbedtls_ctr_drbg_free(&c->rng);
    mbedtls_entropy_free(&c->entropy);
}

static bool connect_tls(void *ctx, const char *host)
{
    client_t *c = ctx;
    c->initialized = true;
    mbedtls_net_init(&c->net);
    mbedtls_ssl_init(&c->ssl);
    mbedtls_ssl_config_init(&c->cfg);
    mbedtls_x509_crt_init(&c->ca);
    mbedtls_entropy_init(&c->entropy);
    mbedtls_ctr_drbg_init(&c->rng);
    if (mbedtls_ctr_drbg_seed(&c->rng, mbedtls_entropy_func, &c->entropy, NULL, 0) ||
        mbedtls_x509_crt_parse_file(&c->ca, c->ca_path) ||
        mbedtls_ssl_config_defaults(&c->cfg, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT))
        goto fail;
    mbedtls_ssl_conf_authmode(&c->cfg, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&c->cfg, &c->ca, NULL);
    mbedtls_ssl_conf_rng(&c->cfg, mbedtls_ctr_drbg_random, &c->rng);
    mbedtls_ssl_conf_read_timeout(&c->cfg, 3000);
    if (mbedtls_ssl_setup(&c->ssl, &c->cfg) ||
        mbedtls_ssl_set_hostname(&c->ssl, host) ||
        mbedtls_net_connect(&c->net, "127.0.0.1", c->port, MBEDTLS_NET_PROTO_TCP))
        goto fail;
    mbedtls_ssl_set_bio(&c->ssl, &c->net, mbedtls_net_send,
                        mbedtls_net_recv, mbedtls_net_recv_timeout);
    if (!mbedtls_ssl_handshake(&c->ssl) && !mbedtls_ssl_get_verify_result(&c->ssl))
        return true;
fail:
    disconnect_tls(c);
    return false;
}

static int write_tls(void *ctx, const uint8_t *p, size_t n)
{
    // Exercise the shared request writer's partial-write handling.
    return mbedtls_ssl_write(&((client_t *)ctx)->ssl, p, n > 47 ? 47 : n);
}

static int read_tls(void *ctx, uint8_t *p, size_t n)
{
    int rc = mbedtls_ssl_read(&((client_t *)ctx)->ssl, p, n > 733 ? 733 : n);
    return rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ? 0 : rc;
}

fw_tls_t fixture_tls(const char *ca_path, int port)
{
    static client_t c;
    c.ca_path = ca_path;
    snprintf(c.port, sizeof c.port, "%d", port);
    return (fw_tls_t){.ctx = &c, .open = connect_tls, .close = disconnect_tls,
                      .read = read_tls, .write = write_tls};
}
