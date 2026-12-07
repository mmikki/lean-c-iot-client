#include "identity.h"

#include <stdbool.h>
#include <string.h>

#include <psa/crypto.h>

#include "iotc_p11_driver.h"
#include "log.h"

static int tls_error(const char *step, int ret)
{
    log_event("identity.error", "\"step\":\"%s\",\"ret\":\"-0x%04x\"", step, (unsigned) -ret);
    return -1;
}

/* The public key from the certificate, for a token without a public key
 * object (PoC-1, finding 5). In SubjectPublicKeyInfo the point is the end of
 * the BIT STRING, so it is the last bytes of the DER. */
static int public_key_from_certificate(p11_identity_t *p, const mbedtls_x509_crt *crt)
{
    uint8_t der[160];
    size_t bits = mbedtls_pk_get_bitlen(&crt->pk), len = 2 * ((bits + 7) / 8) + 1;
    int n = mbedtls_pk_write_pubkey_der(&crt->pk, der, sizeof(der));

    if (n < (int) len) {
        return tls_error("public key from the certificate", n < 0 ? n : -1);
    }
    return p11_set_public_key(p, der + sizeof(der) - len, len);
}

/* The client's Certificate handshake message, with the IDevID and its CA,
 * in bytes. Mbed TLS doesn't fragment outgoing handshake messages, so it
 * must fit in MBEDTLS_SSL_OUT_CONTENT_LEN, or every handshake fails. TLS
 * 1.3's is the larger: a 4-byte handshake header, the request context's
 * length (1) and the list's length (3), then each certificate's length (3)
 * and extensions' length (2) before it. */
static size_t certificate_message_len(const p11_identity_t *p, bool tls13)
{
    size_t per_cert = tls13 ? 5U : 3U, n = p->chain_len > 0U ? 2U : 1U;

    return 4U + (tls13 ? 1U : 0U) + 3U + n * per_cert + p->cert_len + p->chain_len;
}

int identity_open(identity_t *id, const identity_config_t *cfg)
{
    p11_labels_t labels = { cfg->token, cfg->key, NULL, NULL };
    mbedtls_svc_key_id_t key_id = mbedtls_svc_key_id_make(0, IOTC_P11_IDEVID_KEY_ID);
    size_t message_len;
    int ret;

    memset(id, 0, sizeof(*id));
    mbedtls_x509_crt_init(&id->ca);
    mbedtls_x509_crt_init(&id->own);
    mbedtls_pk_init(&id->pk);
    mbedtls_ssl_config_init(&id->conf);

    /* The token before PSA (PoC-1, "R-9"). */
    if (p11_open(&id->p11, cfg->module, &labels, cfg->pin) != 0) {
        p11_close(&id->p11);   /* frees what it had read */
        return -1;
    }
    message_len = certificate_message_len(&id->p11, strcmp(cfg->tls_max, "1.2") != 0);
    if (message_len > MBEDTLS_SSL_OUT_CONTENT_LEN) {
        /* Refuse here, by name, rather than fail every handshake with
         * MBEDTLS_ERR_SSL_BUFFER_TOO_SMALL, -0x008a (README, finding 7). */
        log_event("identity.error", "\"step\":\"certificates too large for the TLS send buffer\","
                  "\"certificate_message\":%lu,\"limit\":%lu,\"cert\":%lu,\"chain\":%lu",
                  (unsigned long) message_len, (unsigned long) MBEDTLS_SSL_OUT_CONTENT_LEN,
                  (unsigned long) id->p11.cert_len, (unsigned long) id->p11.chain_len);
        return -1;
    }
    if (psa_crypto_init() != PSA_SUCCESS) {
        return tls_error("psa_crypto_init", -1);
    }
#if defined(MBEDTLS_ECP_RESTARTABLE)
    /* Restartable ECC (R-8, EVT-4): in a TLS 1.2 ECDHE-ECDSA handshake, the
     * server's chain and its ServerKeyExchange signature are checked through
     * PSA's interruptible verify, at most this many basic ECC operations per
     * handshake step; the step then returns MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS
     * (transport.c). The limit is global to PSA, not per connection. */
    psa_interruptible_set_max_ops(cfg->ecc_max_ops != 0U ? cfg->ecc_max_ops
                                  : PSA_INTERRUPTIBLE_MAX_OPS_UNLIMITED);
#else
    if (cfg->ecc_max_ops != 0U) {
        log_event("identity.error", "\"step\":\"ecc_max_ops needs MBEDTLS_ECP_RESTARTABLE\"");
        return -1;
    }
#endif

    /* The IDevID and its issuing CA, from the token (ID-6). Parsed where
     * p11_open() put them, which lives as long as the identity: a copy on
     * Mbed TLS's heap would hold them twice. */
    ret = mbedtls_x509_crt_parse_der_nocopy(&id->own, id->p11.cert, id->p11.cert_len);
    if (ret == 0 && id->p11.chain_len > 0U) {
        ret = mbedtls_x509_crt_parse_der_nocopy(&id->own, id->p11.chain, id->p11.chain_len);
    }
    if (ret != 0) {
        return tls_error("parse the certificates", ret);
    }
    if (id->p11.point_len == 0U && public_key_from_certificate(&id->p11, &id->own) != 0) {
        return -1;
    }

    /* TLS sees a key ID, never the key. */
    ret = mbedtls_pk_wrap_psa(&id->pk, key_id);
    if (ret != 0) {
        return tls_error("wrap the token key", ret);
    }
    ret = mbedtls_x509_crt_parse(&id->ca, cfg->ca, cfg->ca_len);
    if (ret != 0) {
        return tls_error("parse the trust anchors", ret);
    }

    ret = mbedtls_ssl_config_defaults(&id->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                      MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) {
        return tls_error("config defaults", ret);
    }
    mbedtls_ssl_conf_authmode(&id->conf, MBEDTLS_SSL_VERIFY_REQUIRED);           /* TLS-4 */
    mbedtls_ssl_conf_ca_chain(&id->conf, &id->ca, NULL);
    mbedtls_ssl_conf_min_tls_version(&id->conf, MBEDTLS_SSL_VERSION_TLS1_2);      /* TLS-2 */
    mbedtls_ssl_conf_max_tls_version(&id->conf, strcmp(cfg->tls_max, "1.2") == 0
                                     ? MBEDTLS_SSL_VERSION_TLS1_2 : MBEDTLS_SSL_VERSION_TLS1_3);
    ret = mbedtls_ssl_conf_own_cert(&id->conf, &id->own, &id->pk);
    if (ret != 0) {
        return tls_error("own certificate", ret);
    }
    log_event("identity.opened", "\"key_bits\":%lu,\"chain\":%s,\"certificate_message\":%lu,\"limit\":%lu",
              (unsigned long) id->p11.bits, id->p11.chain_len > 0U ? "true" : "false",
              (unsigned long) message_len, (unsigned long) MBEDTLS_SSL_OUT_CONTENT_LEN);
    return 0;
}

void identity_close(identity_t *id)
{
    mbedtls_ssl_config_free(&id->conf);
    mbedtls_pk_free(&id->pk);
    mbedtls_x509_crt_free(&id->own);
    mbedtls_x509_crt_free(&id->ca);
    p11_close(&id->p11);
    mbedtls_psa_crypto_free();
}
