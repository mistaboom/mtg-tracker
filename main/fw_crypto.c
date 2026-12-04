#include "fw_install.h"
#include "mbedtls/asn1write.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include <string.h>

#ifdef ESP_PLATFORM
extern const char fw_public_pem[] asm("_binary_fw_public_pem_start");
#else
extern const char fw_public_pem[];
#endif

// Convert the two fixed-width unsigned scalars to the ASN.1 sequence
// expected by pk_verify. No variable-length encodings cross the wire.
static size_t signature_der(const uint8_t raw[64], uint8_t out[72])
{
    unsigned char *p = out + 72;
    mbedtls_mpi v;
    mbedtls_mpi_init(&v);
    bool ok = true;
    for (int i = 1; i >= 0 && ok; --i)
        ok = !mbedtls_mpi_read_binary(&v, raw + 32 * i, 32) &&
             mbedtls_asn1_write_mpi(&p, out, &v) > 0;
    mbedtls_mpi_free(&v);
    if (!ok || mbedtls_asn1_write_len(&p, out, (size_t)(out + 72 - p)) < 0 ||
        mbedtls_asn1_write_tag(&p, out, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) < 0)
        return 0;
    return (size_t)(out + 72 - p);
}

bool fw_authentic(const fw_manifest_t *m, uint32_t capacity)
{
    static const char board[12] = "ws-s3-216", project[24] = "lvgl_demo_v9";
    if (!m || memcmp(m->bytes, "MTG1", 4) || !fw_version(m) || !fw_length(m) ||
        fw_length(m) > capacity || memcmp(m->bytes + 12, board, sizeof board) ||
        memcmp(m->bytes + 24, project, sizeof project)) return false;
    uint8_t hash[32], der[72];
    size_t n = signature_der(m->bytes + FW_SIGNED, der);
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    bool ok = n && !mbedtls_sha256(m->bytes, FW_SIGNED, hash, 0) &&
        !mbedtls_pk_parse_public_key(&key, (const unsigned char *)fw_public_pem,
                                     strlen(fw_public_pem) + 1) &&
        mbedtls_pk_can_do(&key, MBEDTLS_PK_ECDSA) &&
        mbedtls_ecp_keypair_get_group_id(mbedtls_pk_ec(key)) == MBEDTLS_ECP_DP_SECP256R1 &&
        !mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, hash, sizeof hash, der + sizeof der - n, n);
    mbedtls_pk_free(&key);
    return ok;
}
