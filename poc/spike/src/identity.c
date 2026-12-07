#include "identity.h"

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

int identity_open(identity_t *id, const identity_config_t *cfg)
{
    p11_labels_t labels = { cfg->token, cfg->key, NULL, NULL };
    mbedtls_svc_key_id_t key_id = mbedtls_svc_key_id_make(0, IOTC_P11_IDEVID_KEY_ID);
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
    if (psa_crypto_init() != PSA_SUCCESS) {
        return tls_error("psa_crypto_init", -1);
    }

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
    log_event("identity.opened", "\"key_bits\":%lu,\"chain\":%s", (unsigned long) id->p11.bits,
              id->p11.chain_len > 0U ? "true" : "false");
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
