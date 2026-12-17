/* A TLS server in the test's process (tls_server.h). */
#include "tls_server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"

const char *tls_test_file(const char *name)
{
    static char path[512];
    const char *dir = getenv("IOTC_TEST_TOKENS");

    TEST_ASSERT_NOT_NULL_MESSAGE(dir, "IOTC_TEST_TOKENS: the token fixture's directory, which ctest sets");
    (void)snprintf(path, sizeof(path), "%s/%s.der", dir != NULL ? dir : ".", name);
    return path;
}

iotc_blob_t tls_test_der(unsigned int slot, const char *name)
{
    static uint8_t buf[4][2048];
    iotc_blob_t b = { buf[slot % 4U], 0 };
    FILE *f = fopen(tls_test_file(name), "rb");

    TEST_ASSERT_NOT_NULL_MESSAGE(f, name);
    if (f != NULL) {
        b.len = fread(buf[slot % 4U], 1, sizeof(buf[0]), f);
        (void)fclose(f);
    }
    return b;
}

/* The client's bytes, from the fake socket's tx: what has been read is
 * dropped, so the socket never fills. */
static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    iotc_pal_t *p = ctx;

    if (p->tx_len == 0U) {
        return MBEDTLS_ERR_SSL_WANT_READ;
    }
    if (len > p->tx_len) {
        len = p->tx_len;
    }
    memcpy(buf, p->tx, len);
    memmove(p->tx, &p->tx[len], p->tx_len - len);
    p->tx_len -= len;
    return (int)len;
}

/* To the client: what it has read from the fake socket's rx is dropped. */
static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    iotc_pal_t *p = ctx;

    memmove(p->rx, &p->rx[p->rx_pos], p->rx_len - p->rx_pos);
    p->rx_len -= p->rx_pos;
    p->rx_pos = 0;
    if (len > sizeof(p->rx) - p->rx_len) {
        len = sizeof(p->rx) - p->rx_len;
    }
    if (len == 0U) {
        return MBEDTLS_ERR_SSL_WANT_WRITE;
    }
    fake_pal_server_sends(p, buf, len);
    return (int)len;
}

static int on_sni(void *ctx, mbedtls_ssl_context *ssl, const unsigned char *name, size_t len)
{
    tls_server_t *s = ctx;

    (void)ssl;
    if (len >= sizeof(s->sni)) {
        len = sizeof(s->sni) - 1U;
    }
    memcpy(s->sni, name, len);
    s->sni[len] = '\0';
    return 0;
}

static void load(mbedtls_x509_crt *crt, unsigned int slot, const char *name)
{
    iotc_blob_t b = tls_test_der(slot, name);

    TEST_ASSERT_EQUAL_INT_MESSAGE(0, mbedtls_x509_crt_parse_der(crt, b.data, b.len), name);
}

void tls_server_init(tls_server_t *s, iotc_pal_t *pal, const tls_server_opts_t *o)
{
    char cert[64];
    iotc_blob_t key;

    memset(s, 0, sizeof(*s));
    s->pal = pal;
    s->result = MBEDTLS_ERR_SSL_WANT_READ;
    mbedtls_ssl_config_init(&s->conf);
    mbedtls_ssl_init(&s->ssl);
    mbedtls_x509_crt_init(&s->cert);
    mbedtls_x509_crt_init(&s->client_root);
    mbedtls_pk_init(&s->key);

    /* "leaf+ca": the leaf, then the certificates it sends with it. */
    for (const char *name = o->cert; name != NULL && *name != '\0';) {
        const char *end = strchr(name, '+');
        int len = end != NULL ? (int)(end - name) : (int)strlen(name);

        (void)snprintf(cert, sizeof(cert), "server/%.*s", len, name);
        load(&s->cert, 0, cert);
        name = end != NULL ? end + 1 : NULL;
    }
    load(&s->client_root, 1, o->client_root);
    key = tls_test_der(2, "server/key");
    TEST_ASSERT_EQUAL_INT(0, mbedtls_pk_parse_key(&s->key, key.data, key.len, NULL, 0));

    TEST_ASSERT_EQUAL_INT(0, mbedtls_ssl_config_defaults(&s->conf, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
                                                         MBEDTLS_SSL_PRESET_DEFAULT));
    s->verify_after = o->verify_after;
    s->alert_after = o->alert_after;
    /* The IDevID, as AWS IoT Core asks. */
    mbedtls_ssl_conf_authmode(&s->conf, o->verify_after ? MBEDTLS_SSL_VERIFY_OPTIONAL : MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&s->conf, &s->client_root, NULL);
    mbedtls_ssl_conf_max_tls_version(&s->conf, (mbedtls_ssl_protocol_version)o->max_version);
    mbedtls_ssl_conf_sni(&s->conf, on_sni, s);
    if (o->alpn != NULL) {
        s->alpn[0] = o->alpn;
        TEST_ASSERT_EQUAL_INT(0, mbedtls_ssl_conf_alpn_protocols(&s->conf, s->alpn));
    }
    TEST_ASSERT_EQUAL_INT(0, mbedtls_ssl_conf_own_cert(&s->conf, &s->cert, &s->key));
    TEST_ASSERT_EQUAL_INT(0, mbedtls_ssl_setup(&s->ssl, &s->conf));
    mbedtls_ssl_set_bio(&s->ssl, pal, bio_send, bio_recv, NULL);
}

void tls_server_step(tls_server_t *s)
{
    if (!s->done) {
        s->result = mbedtls_ssl_handshake(&s->ssl);
        if (s->result == MBEDTLS_ERR_SSL_WANT_READ || s->result == MBEDTLS_ERR_SSL_WANT_WRITE) {
            return;
        }
        s->done = true;
        if (s->result != 0) {
            return;   /* Mbed TLS sent the client its alert */
        }
        if (s->verify_after && mbedtls_ssl_get_verify_result(&s->ssl) != 0U) {
            s->result = MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
            tls_server_alert(s, MBEDTLS_SSL_ALERT_MSG_BAD_CERT);
            return;
        }
        if (s->alert_after != 0U) {
            s->result = MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE;
            tls_server_alert(s, s->alert_after);
            return;
        }
    }
    for (;;) {
        int r = mbedtls_ssl_read(&s->ssl, &s->plain[s->plain_len], sizeof(s->plain) - s->plain_len);

        if (r > 0) {
            s->plain_len += (size_t)r;
            continue;
        }
        if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
            s->close_notify = true;
        }
        return;
    }
}

void tls_server_send(tls_server_t *s, const void *data, size_t len)
{
    TEST_ASSERT_EQUAL_INT((int)len, mbedtls_ssl_write(&s->ssl, data, len));
}

void tls_server_alert(tls_server_t *s, unsigned char alert)
{
    TEST_ASSERT_EQUAL_INT(0, mbedtls_ssl_send_alert_message(&s->ssl, MBEDTLS_SSL_ALERT_LEVEL_FATAL, alert));
}

void tls_server_free(tls_server_t *s)
{
    mbedtls_ssl_free(&s->ssl);
    mbedtls_ssl_config_free(&s->conf);
    mbedtls_x509_crt_free(&s->cert);
    mbedtls_x509_crt_free(&s->client_root);
    mbedtls_pk_free(&s->key);
}
