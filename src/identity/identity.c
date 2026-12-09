/*
 * The device's identity on PKCS#11 (architecture, section 6; from the
 * spike's identity.c): src/core/identity.h describes it.
 *
 * In PoC-1's order: the token first, then PSA, so that a software token
 * on this Mbed TLS (Q-2) has started before PSA does (R-9).
 */
#include <string.h>

#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include "core.h"
#include "identity.h"
#include "iotc_p11_driver.h"
#include "p11.h"
#include "tls.h"

static struct {
    bool open;
    iotc_p11_certs_t certs;
    mbedtls_x509_crt chain;     /* the IDevID, then its CA certificates, parsed in place */
    mbedtls_pk_context key;     /* the token's key, as a PSA key ID */
    size_t message_len;         /* the TLS Certificate message (ID-12) */
} id;

static void close_identity(void)
{
    if (!id.open) {
        return;
    }
    if (iotc_tls_release != NULL) {
        iotc_tls_release();   /* its keys are PSA's, and its chain is ours */
    }
    mbedtls_pk_free(&id.key);
    mbedtls_x509_crt_free(&id.chain);
    iotc_p11_close(&id.certs);
    mbedtls_psa_crypto_free();
    id.open = false;
}

static iotc_status_t failed(iotc_t *c, iotc_id_check_t check, int32_t error)
{
    if (IOTC_LOG_ON(IOTC_LOG_ERROR)) {
        const iotc_log_field_t f[4] = {
            IOTC_F_NAME(IOTC_KEY_CHECK, check),
            IOTC_F_I32(IOTC_KEY_ERROR, error),
            IOTC_F_U32(IOTC_KEY_BYTES, id.message_len),
            IOTC_F_U32(IOTC_KEY_LIMIT, MBEDTLS_SSL_OUT_CONTENT_LEN),
        };

        iotc_log(c, IOTC_LOG_ERROR, IOTC_LOG_IDENTITY_FAILED, f, check == IOTC_ID_TOO_LARGE ? 4U : 2U);
    }
    close_identity();
    return IOTC_E_IDENTITY;
}

/* The client's Certificate message in bytes. Mbed TLS doesn't fragment
 * outgoing handshake messages, so it must fit MBEDTLS_SSL_OUT_CONTENT_LEN,
 * or every handshake fails (spike, finding 7). TLS 1.3's is the larger: a
 * 4-byte header, the request context's length (1) and the list's length
 * (3), then each certificate's length (3) and its extensions' length (2). */
static size_t certificate_message_len(const iotc_p11_certs_t *certs)
{
#if defined(MBEDTLS_SSL_PROTO_TLS1_3)
    size_t len = 4U + 1U + 3U;
    const size_t per_cert = 3U + 2U;
#else
    size_t len = 4U + 3U;
    const size_t per_cert = 3U;
#endif

    for (unsigned int i = 0; i < certs->n; i++) {
        len += per_cert + certs->len[i];
    }
    return len;
}

/* The key types this build supports (ID-5): ECDSA on P-256, and on P-384
 * if the crypto configuration has it. */
static bool key_type_supported(const mbedtls_pk_context *pk)
{
    size_t bits = mbedtls_pk_get_bitlen(pk);

    if (mbedtls_pk_get_key_type(pk) != PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1)) {
        return false;
    }
#if defined(PSA_WANT_ECC_SECP_R1_384)
    if (bits == 384U) {
        return true;
    }
#endif
    return bits == 256U;
}

/* The token's key signs, and the IDevID's public key verifies it: the
 * one check that works with every token, whether or not it has a public
 * key object. */
static int key_matches(mbedtls_pk_context *cert_pk)
{
    uint8_t hash[32];
    uint8_t sig[MBEDTLS_PK_SIGNATURE_MAX_SIZE];
    size_t sig_len = 0;
    int ret;

    if (psa_generate_random(hash, sizeof(hash)) != PSA_SUCCESS) {
        return -1;
    }
    ret = mbedtls_pk_sign(&id.key, MBEDTLS_MD_SHA256, hash, sizeof(hash), sig, sizeof(sig), &sig_len);
    if (ret == 0) {
        ret = mbedtls_pk_verify(cert_pk, MBEDTLS_MD_SHA256, hash, sizeof(hash), sig, sig_len);
    }
    return ret;
}

/* The subject's serialNumber, if it is a topic level that the contract
 * allows: [A-Za-z0-9._:-], 1 to 64 characters (api/schemas/common.schema.json).
 * It names the device's topics (REG-2), so a subject with more than one is
 * refused: which of them a cloud's policy takes is its own choice. */
static bool serial_from(const mbedtls_x509_name *name, char *out)
{
    bool found = false;

    for (; name != NULL; name = name->next) {
        if (MBEDTLS_OID_CMP(MBEDTLS_OID_AT_SERIAL_NUMBER, &name->oid) != 0) {
            continue;
        }
        if (found || name->val.len == 0U || name->val.len > IOTC_SERIAL_MAX) {
            return false;
        }
        for (size_t i = 0; i < name->val.len; i++) {
            char ch = (char)name->val.p[i];
            bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                      ch == '.' || ch == '_' || ch == ':' || ch == '-';

            if (!ok) {
                return false;
            }
            out[i] = ch;
        }
        out[name->val.len] = '\0';
        found = true;
    }
    return found;
}

iotc_status_t iotc_identity_open(iotc_t *c)
{
    void *functions = NULL;
    uint8_t point[IOTC_P11_POINT_MAX];
    size_t point_len = 0;
    uint32_t rv = 0;
    iotc_id_check_t check;
    psa_status_t status;
    int ret = 0;

    iotc_tls_pool_init();
    close_identity();
    memset(&id, 0, sizeof(id));
    mbedtls_x509_crt_init(&id.chain);
    mbedtls_pk_init(&id.key);
    id.open = true;

    if (pal_pkcs11(c->pal, c->cfg.identity.module_path, &functions) != IOTC_OK || functions == NULL) {
        return failed(c, IOTC_ID_TOKEN_LIBRARY, 0);
    }
    check = iotc_p11_open(functions, &c->cfg.identity, &id.certs, &rv);
    if (check != IOTC_ID_OK) {
        return failed(c, check, (int32_t)rv);
    }
    id.message_len = certificate_message_len(&id.certs);
    if (id.message_len > MBEDTLS_SSL_OUT_CONTENT_LEN) {
        /* Refused here, by name, not by every handshake failing with
         * MBEDTLS_ERR_SSL_BUFFER_TOO_SMALL (ID-12, R-13). */
        return failed(c, IOTC_ID_TOO_LARGE, 0);
    }
    status = psa_crypto_init();
    if (status != PSA_SUCCESS) {
        return failed(c, IOTC_ID_CRYPTO, status);
    }
    /* Parsed where the token's copies are: a copy in the pool would hold
     * them twice (spike, finding 8). */
    ret = mbedtls_x509_crt_parse_der_nocopy(&id.chain, id.certs.der[0], id.certs.len[0]);
    if (ret == MBEDTLS_ERR_PK_UNKNOWN_NAMED_CURVE || ret == MBEDTLS_ERR_PK_UNKNOWN_PK_ALG) {
        /* The IDevID's key is one this build has no code for: P-384
         * without PSA_WANT_ECC_SECP_R1_384, or not ECDSA (ID-5). */
        return failed(c, IOTC_ID_KEY_TYPE, ret);
    }
    for (unsigned int i = 1; i < id.certs.n && ret == 0; i++) {
        ret = mbedtls_x509_crt_parse_der_nocopy(&id.chain, id.certs.der[i], id.certs.len[i]);
    }
    if (ret != 0) {
        return failed(c, IOTC_ID_PARSE, ret);
    }
    if (!key_type_supported(&id.chain.pk)) {
        return failed(c, IOTC_ID_KEY_TYPE, (int32_t)mbedtls_pk_get_bitlen(&id.chain.pk));
    }
    /* The driver gives PSA the IDevID's public key; the signature below
     * shows it is the token key's. */
    ret = mbedtls_pk_write_pubkey_psa(&id.chain.pk, point, sizeof(point), &point_len);
    if (ret != 0) {
        return failed(c, IOTC_ID_PARSE, ret);
    }
    iotc_p11_set_public_key(mbedtls_pk_get_bitlen(&id.chain.pk), point, point_len);
    /* TLS sees a key ID, never the key (ID-3). */
    ret = mbedtls_pk_wrap_psa(&id.key, mbedtls_svc_key_id_make(0, IOTC_P11_IDEVID_KEY_ID));
    if (ret == 0) {
        ret = key_matches(&id.chain.pk);
    }
    if (ret != 0) {
        return failed(c, IOTC_ID_KEY_MISMATCH, ret);
    }
    /* The serial number is the device's name in every topic (REG-2), so
     * it is needed even with a client ID of the application's own. */
    if (!serial_from(&id.chain.subject, c->serial)) {
        return failed(c, IOTC_ID_SERIAL, 0);
    }
    if (c->cfg.client_id == NULL && strlen(c->serial) > c->cfg.profile->client_id_max) {
        return failed(c, IOTC_ID_CLIENT_ID, 0);
    }

    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[4] = {
            IOTC_F_U32(IOTC_KEY_KEY_BITS, mbedtls_pk_get_bitlen(&id.chain.pk)),
            IOTC_F_U32(IOTC_KEY_CERTS, id.certs.n),
            IOTC_F_U32(IOTC_KEY_BYTES, id.message_len),
            IOTC_F_U32(IOTC_KEY_LIMIT, MBEDTLS_SSL_OUT_CONTENT_LEN),
        };

        iotc_log(c, IOTC_LOG_INFO, IOTC_LOG_IDENTITY_OPENED, f, 4);
    }
    return IOTC_OK;
}

int iotc_identity_own_cert(mbedtls_ssl_config *conf)
{
    return id.open ? mbedtls_ssl_conf_own_cert(conf, &id.chain, &id.key) : -1;
}
