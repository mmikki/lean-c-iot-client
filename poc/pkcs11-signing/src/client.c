/*
 * PoC-1: the client, shared by the Linux and FreeRTOS builds. See client.h.
 * Builds against Mbed TLS 3.6 and 4.x.
 */
#include "client.h"

#include <string.h>

#include <mbedtls/build_info.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>
#if MBEDTLS_VERSION_MAJOR < 4
#include <mbedtls/psa_util.h>
#endif

#include "iotc_p11_driver.h"
#include "log.h"
#include "p11.h"
#include "platform.h"

static const poc_client_config_t *config;

static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    int n = config->send(ctx, buf, len);
    return n >= 0 ? n : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    int n = config->recv(ctx, buf, len);
    if (n == 0) {
        return MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
    }
    return n > 0 ? n : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

static int tls_error(const char *step, int ret)
{
    log_event("tls.error", "\"step\":\"%s\",\"ret\":\"-0x%04x\"", step, (unsigned) -ret);
    return 1;
}

/* Read exactly len bytes of application data. */
static int read_full(mbedtls_ssl_context *ssl, uint8_t *buf, size_t len)
{
    size_t got = 0;
    while (got < len) {
        int ret = mbedtls_ssl_read(ssl, buf + got, len - got);
        if (ret > 0) {
            got += (size_t) ret;
        } else if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
            return ret == 0 ? MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY : ret;
        }
    }
    return 0;
}

static int write_full(mbedtls_ssl_context *ssl, const uint8_t *buf, size_t len)
{
    size_t done = 0;
    while (done < len) {
        int ret = mbedtls_ssl_write(ssl, buf + done, len - done);
        if (ret > 0) {
            done += (size_t) ret;
        } else if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
            return ret;
        }
    }
    return 0;
}

/* A minimal MQTT 3.1.1 CONNECT: clean session, keep-alive 60 s. */
static size_t mqtt_connect_packet(uint8_t *p, size_t size, const char *client_id)
{
    size_t id_len = strlen(client_id), rem = 10 + 2 + id_len;
    static const uint8_t vh[] = { 0, 4, 'M', 'Q', 'T', 'T', 4, 0x02, 0, 60 };

    if (rem > 127 || rem + 2 > size) {
        return 0;
    }
    p[0] = 0x10;
    p[1] = (uint8_t) rem;
    memcpy(p + 2, vh, sizeof(vh));
    p[12] = (uint8_t) (id_len >> 8);
    p[13] = (uint8_t) id_len;
    memcpy(p + 14, client_id, id_len);
    return rem + 2;
}

/* The public key from the certificate, for a token without a public key
 * object. In SubjectPublicKeyInfo the point is the end of the BIT STRING,
 * so it is the last bytes of the DER. */
static int public_key_from_certificate(p11_identity_t *id, const mbedtls_x509_crt *crt)
{
    uint8_t der[160];
    size_t bits = mbedtls_pk_get_bitlen(&crt->pk), len = 2 * ((bits + 7) / 8) + 1;
    int n = mbedtls_pk_write_pubkey_der(&crt->pk, der, sizeof(der));

    if (n < (int) len) {
        return tls_error("public key from the certificate", n < 0 ? n : -1);
    }
    /* mbedtls_pk_write_pubkey_der() writes at the end of the buffer. */
    return p11_set_public_key(id, der + sizeof(der) - len, len);
}

int poc_client_run(const poc_client_config_t *cfg)
{
    p11_identity_t id;
    mbedtls_x509_crt ca, own;
    mbedtls_pk_context pk;
    mbedtls_ssl_config conf;
    mbedtls_ssl_context ssl;
    mbedtls_svc_key_id_t key_id = mbedtls_svc_key_id_make(0, IOTC_P11_IDEVID_KEY_ID);
    p11_labels_t labels = { cfg->token, cfg->key, cfg->cert_label, cfg->ca_label };
    uint8_t packet[256], connack[4];
    size_t len;
    uint64_t start;
    int ret, rc = 1;

    config = cfg;
    memset(&id, 0, sizeof(id));
    mbedtls_x509_crt_init(&ca);
    mbedtls_x509_crt_init(&own);
    mbedtls_pk_init(&pk);
    mbedtls_ssl_config_init(&conf);
    mbedtls_ssl_init(&ssl);

    log_event("client.started", "\"mbedtls\":\"%s\",\"tls\":\"%s\"",
              MBEDTLS_VERSION_STRING, cfg->tls);

    /* 1. The identity: the key stays in the token. The token comes first:
     * corePKCS11's C_Initialize re-initialises PSA's global mutexes, which
     * is safe only before anything else uses PSA (README, "R-9"). */
    if (p11_open(&id, cfg->module, &labels, cfg->pin) != 0) {
        goto out;
    }
    if (psa_crypto_init() != PSA_SUCCESS) {
        log_event("psa.error", "\"step\":\"psa_crypto_init\"");
        goto out;
    }

    /* 2. The certificate and its issuing CA, both read from the token (ID-6). */
    ret = mbedtls_x509_crt_parse_der(&own, id.cert, id.cert_len);
    if (ret == 0 && id.chain_len > 0) {
        ret = mbedtls_x509_crt_parse_der(&own, id.chain, id.chain_len);
    }
    if (ret != 0) {
        rc = tls_error("parse the certificates", ret);
        goto out;
    }
    if (id.point_len == 0 && public_key_from_certificate(&id, &own) != 0) {
        goto out;
    }

    /* 3. Wrap the built-in PSA key: TLS sees a key ID, never the key. */
#if MBEDTLS_VERSION_MAJOR >= 4
    ret = mbedtls_pk_wrap_psa(&pk, key_id);
#else
    ret = mbedtls_pk_setup_opaque(&pk, key_id);
#endif
    if (ret != 0) {
        rc = tls_error("wrap the token key", ret);
        goto out;
    }
    ret = mbedtls_x509_crt_parse(&ca, cfg->ca, cfg->ca_len);
    if (ret != 0) {
        rc = tls_error("parse the trust anchors", ret);
        goto out;
    }

    /* 4. TLS configuration. */
    ret = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                      MBEDTLS_SSL_TRANSPORT_STREAM,
                                      MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) {
        rc = tls_error("config defaults", ret);
        goto out;
    }
#if MBEDTLS_VERSION_MAJOR < 4
    mbedtls_ssl_conf_rng(&conf, mbedtls_psa_get_random, MBEDTLS_PSA_RANDOM_STATE);
#endif
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);   /* TLS-4 */
    mbedtls_ssl_conf_ca_chain(&conf, &ca, NULL);
    mbedtls_ssl_conf_min_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2); /* TLS-2 */
    mbedtls_ssl_conf_max_tls_version(&conf, strcmp(cfg->tls, "1.2") == 0
                                     ? MBEDTLS_SSL_VERSION_TLS1_2
                                     : MBEDTLS_SSL_VERSION_TLS1_3);
    ret = mbedtls_ssl_conf_own_cert(&conf, &own, &pk);
    if (ret != 0) {
        rc = tls_error("own certificate", ret);
        goto out;
    }
    ret = mbedtls_ssl_setup(&ssl, &conf);
    if (ret == 0) {
        ret = mbedtls_ssl_set_hostname(&ssl, cfg->server_name);  /* TLS-4, TLS-5 */
    }
    if (ret != 0) {
        rc = tls_error("setup", ret);
        goto out;
    }

    /* 5. Handshake. */
    mbedtls_ssl_set_bio(&ssl, cfg->net, bio_send, bio_recv, NULL);
    start = poc_now_us();
    while ((ret = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
            log_event("tls.handshake_failed", "\"ret\":\"-0x%04x\",\"verify\":%u,\"signatures\":%u",
                      (unsigned) -ret, (unsigned) mbedtls_ssl_get_verify_result(&ssl), id.sign_count);
            goto out;
        }
    }
    log_event("tls.handshake", "\"version\":\"%s\",\"ciphersuite\":\"%s\",\"us\":%llu,"
              "\"signatures\":%u,\"sign_us_max\":%llu",
              mbedtls_ssl_get_version(&ssl), mbedtls_ssl_get_ciphersuite(&ssl),
              (unsigned long long) (poc_now_us() - start), id.sign_count,
              (unsigned long long) id.sign_us_max);

    /* 6. MQTT CONNECT and CONNACK. */
    len = mqtt_connect_packet(packet, sizeof(packet), cfg->client_id);
    ret = len ? write_full(&ssl, packet, len) : MBEDTLS_ERR_SSL_BAD_INPUT_DATA;
    if (ret != 0) {
        rc = tls_error("send CONNECT", ret);
        goto out;
    }
    ret = read_full(&ssl, connack, sizeof(connack));
    if (ret != 0) {
        rc = tls_error("read CONNACK", ret);
        goto out;
    }
    if (connack[0] != 0x20 || connack[1] != 2) {
        log_event("mqtt.error", "\"what\":\"not a CONNACK\",\"byte0\":%u", connack[0]);
        goto out;
    }
    log_event("mqtt.connack", "\"session_present\":%u,\"return_code\":%u",
              connack[2] & 1u, connack[3]);
    rc = connack[3] == 0 ? 0 : 1;

    /* 7. DISCONNECT, then close the TLS connection. */
    packet[0] = 0xe0;
    packet[1] = 0;
    (void) write_full(&ssl, packet, 2);
    (void) mbedtls_ssl_close_notify(&ssl);
    log_event("client.done", "\"signatures\":%u", id.sign_count);

out:
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_pk_free(&pk);
    mbedtls_x509_crt_free(&own);
    mbedtls_x509_crt_free(&ca);
    p11_close(&id);
    mbedtls_psa_crypto_free();
    return rc;
}
