/*
 * PoC-1: a TLS client whose private key stays in a PKCS#11 token.
 *
 * It opens the IDevID in the token, connects to an MQTT broker over mutual
 * TLS with Mbed TLS, sends a minimal MQTT 3.1.1 CONNECT, reads the CONNACK
 * and disconnects. Every step is a JSON log event on stderr, which the tests
 * check with tiny-test-harness.
 *
 * The client blocks: making it non-blocking is PoC-2's question, not this
 * one's. It builds against Mbed TLS 3.6 and 4.x.
 *
 *   poc-client --host H --port P --ca FILE --module SO --token LABEL
 *              --key LABEL [--pin-file FILE] [--tls 1.2|1.3] [--client-id ID]
 *              [--server-name NAME]
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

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

typedef struct {
    const char *host, *port, *ca, *module, *token, *key, *pin_file;
    const char *tls, *client_id, *server_name;
} options_t;

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000000u + (uint64_t) ts.tv_nsec / 1000u;
}

static int parse(int argc, char **argv, options_t *o)
{
    memset(o, 0, sizeof(*o));
    o->tls = "1.3";
    o->client_id = "poc-1";
    o->server_name = "localhost";
    for (int i = 1; i + 1 < argc; i += 2) {
        const char *k = argv[i], *v = argv[i + 1];
        if (!strcmp(k, "--host")) o->host = v;
        else if (!strcmp(k, "--port")) o->port = v;
        else if (!strcmp(k, "--ca")) o->ca = v;
        else if (!strcmp(k, "--module")) o->module = v;
        else if (!strcmp(k, "--token")) o->token = v;
        else if (!strcmp(k, "--key")) o->key = v;
        else if (!strcmp(k, "--pin-file")) o->pin_file = v;
        else if (!strcmp(k, "--tls")) o->tls = v;
        else if (!strcmp(k, "--client-id")) o->client_id = v;
        else if (!strcmp(k, "--server-name")) o->server_name = v;
        else return -1;
    }
    return (o->host && o->port && o->ca && o->module && o->token && o->key) ? 0 : -1;
}

static int read_pin(const char *path, char *pin, size_t size)
{
    FILE *fp = fopen(path, "r");
    size_t n;

    if (fp == NULL) {
        return -1;
    }
    n = fread(pin, 1, size - 1, fp);
    fclose(fp);
    while (n > 0 && (pin[n - 1] == '\n' || pin[n - 1] == '\r')) {
        n--;
    }
    pin[n] = '\0';
    return 0;
}

static int tcp_connect(const char *host, const char *port)
{
    struct addrinfo hints = { 0 }, *res, *ai;
    int fd = -1;

    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0) {
        return -1;
    }
    for (ai = res; ai != NULL; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd >= 0 && getenv("POC_TCP_NODELAY") != NULL) {
            /* Measurement switch: see README, "TLS 1.2 handshake time". */
            int one = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        }
        if (fd >= 0 && connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            break;
        }
        if (fd >= 0) {
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(res);
    return fd;
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    ssize_t n = send(*(int *) ctx, buf, len, MSG_NOSIGNAL);
    return n >= 0 ? (int) n : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    ssize_t n = recv(*(int *) ctx, buf, len, 0);
    if (n == 0) {
        return MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
    }
    return n > 0 ? (int) n : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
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

int main(int argc, char **argv)
{
    options_t o;
    p11_identity_t id;
    char pin[128] = "";
    mbedtls_x509_crt ca, own;
    mbedtls_pk_context pk;
    mbedtls_ssl_config conf;
    mbedtls_ssl_context ssl;
    mbedtls_svc_key_id_t key_id = mbedtls_svc_key_id_make(0, IOTC_P11_IDEVID_KEY_ID);
    uint8_t packet[256], connack[4];
    size_t len;
    uint64_t start;
    int fd = -1, ret, rc = 1;

    if (parse(argc, argv, &o) != 0) {
        fprintf(stderr, "usage: see the comment at the top of src/main.c\n");
        return 2;
    }
    if (o.pin_file != NULL && read_pin(o.pin_file, pin, sizeof(pin)) != 0) {
        log_event("config.error", "\"what\":\"cannot read the PIN file\"");
        return 2;
    }

    mbedtls_x509_crt_init(&ca);
    mbedtls_x509_crt_init(&own);
    mbedtls_pk_init(&pk);
    mbedtls_ssl_config_init(&conf);
    mbedtls_ssl_init(&ssl);

    log_event("client.started", "\"mbedtls\":\"%s\",\"tls\":\"%s\"",
              MBEDTLS_VERSION_STRING, o.tls);

    if (psa_crypto_init() != PSA_SUCCESS) {
        log_event("psa.error", "\"step\":\"psa_crypto_init\"");
        goto out;
    }

    /* 1. The identity: the key stays in the token. */
    if (p11_open(&id, o.module, o.token, o.key, o.pin_file ? pin : NULL) != 0) {
        goto out;
    }
    memset(pin, 0, sizeof(pin));

    /* 2. Wrap the built-in PSA key: TLS sees a key ID, never the key. */
#if MBEDTLS_VERSION_MAJOR >= 4
    ret = mbedtls_pk_wrap_psa(&pk, key_id);
#else
    ret = mbedtls_pk_setup_opaque(&pk, key_id);
#endif
    if (ret != 0) {
        rc = tls_error("wrap the token key", ret);
        goto out;
    }

    /* 3. The certificate and its issuing CA, both read from the token (ID-6). */
    ret = mbedtls_x509_crt_parse_der(&own, id.cert, id.cert_len);
    if (ret == 0 && id.chain_len > 0) {
        ret = mbedtls_x509_crt_parse_der(&own, id.chain, id.chain_len);
    }
    if (ret != 0) {
        rc = tls_error("parse the certificates", ret);
        goto out;
    }
    ret = mbedtls_x509_crt_parse_file(&ca, o.ca);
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
    mbedtls_ssl_conf_max_tls_version(&conf, strcmp(o.tls, "1.2") == 0
                                     ? MBEDTLS_SSL_VERSION_TLS1_2
                                     : MBEDTLS_SSL_VERSION_TLS1_3);
    ret = mbedtls_ssl_conf_own_cert(&conf, &own, &pk);
    if (ret != 0) {
        rc = tls_error("own certificate", ret);
        goto out;
    }
    ret = mbedtls_ssl_setup(&ssl, &conf);
    if (ret == 0) {
        ret = mbedtls_ssl_set_hostname(&ssl, o.server_name);  /* TLS-4, TLS-5 */
    }
    if (ret != 0) {
        rc = tls_error("setup", ret);
        goto out;
    }

    /* 5. Connect and handshake. */
    fd = tcp_connect(o.host, o.port);
    if (fd < 0) {
        log_event("tcp.error", "\"errno\":%d", errno);
        goto out;
    }
    mbedtls_ssl_set_bio(&ssl, &fd, bio_send, bio_recv, NULL);
    start = now_us();
    while ((ret = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
            log_event("tls.handshake_failed", "\"ret\":\"-0x%04x\",\"verify\":%u,\"signatures\":%u",
                      (unsigned) -ret, mbedtls_ssl_get_verify_result(&ssl), id.sign_count);
            goto out;
        }
    }
    log_event("tls.handshake", "\"version\":\"%s\",\"ciphersuite\":\"%s\",\"us\":%llu,"
              "\"signatures\":%u,\"sign_us_max\":%llu",
              mbedtls_ssl_get_version(&ssl), mbedtls_ssl_get_ciphersuite(&ssl),
              (unsigned long long) (now_us() - start), id.sign_count,
              (unsigned long long) id.sign_us_max);

    /* 6. MQTT CONNECT and CONNACK. */
    len = mqtt_connect_packet(packet, sizeof(packet), o.client_id);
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
    if (fd >= 0) {
        close(fd);
    }
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_pk_free(&pk);
    mbedtls_x509_crt_free(&own);
    mbedtls_x509_crt_free(&ca);
    p11_close(&id);
    mbedtls_psa_crypto_free();
    return rc;
}
