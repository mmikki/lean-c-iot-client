/*
 * A TLS server in the test's own process, for the TLS transport's tests
 * (api-design.md, section 13, decision 2): Mbed TLS's server code, which
 * the test build has (src/tls/config/test), on the other end of the fake
 * PAL's socket. It reads what the client sent (pal->tx) and writes what it
 * sends where the client reads (pal->rx). The certificates are
 * tests/identity/make_tokens.py's, in the directory IOTC_TEST_TOKENS names.
 */
#ifndef TLS_SERVER_H
#define TLS_SERVER_H

#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include "fake_pal.h"

typedef struct {
    const char *cert;           /* server/<cert>.der: "ok", "expired", ...; "via-ca+server-ca" sends a chain */
    const char *client_root;    /* the root it checks the client's IDevID against: "root" or "server/other-root" */
    int max_version;            /* MBEDTLS_SSL_VERSION_TLS1_2 or 1_3 */
    const char *alpn;           /* the protocol it accepts, or NULL */
    /* Check the client's certificate after the handshake, and refuse it
     * with a fatal alert then, under the application's keys, as a TLS 1.3
     * server such as AWS IoT Core does (spike, finding 2). Mbed TLS
     * 4.1.2's own server sends that alert under the handshake's keys,
     * which the client, already past its Finished, can't read. */
    bool verify_after;
    /* Once the handshake is over, send this fatal alert, as a server that
     * refuses the client then, or one in trouble; 0: none. */
    unsigned char alert_after;
} tls_server_opts_t;

typedef struct {
    iotc_pal_t *pal;
    mbedtls_ssl_config conf;
    mbedtls_ssl_context ssl;
    mbedtls_x509_crt cert;
    mbedtls_x509_crt client_root;
    mbedtls_pk_context key;
    const char *alpn[2];
    int result;                 /* the handshake's: 0 when done, else Mbed TLS's error */
    bool done;                  /* the handshake is over */
    bool verify_after;          /* tls_server_opts_t's */
    unsigned char alert_after;  /* tls_server_opts_t's */
    char sni[64];               /* the server name the client sent */
    uint8_t plain[4096];        /* what the client sent, decrypted */
    size_t plain_len;
    bool close_notify;          /* the client sent close_notify */
} tls_server_t;

/* The path of a file the token fixture made. */
const char *tls_test_file(const char *name);
/* A file's bytes, in a buffer that lives until the next call with the same
 * slot (0 to 3). */
iotc_blob_t tls_test_der(unsigned int slot, const char *name);

void tls_server_init(tls_server_t *s, iotc_pal_t *pal, const tls_server_opts_t *o);
/* Do whatever the client's bytes allow: the handshake, or reading. */
void tls_server_step(tls_server_t *s);
/* Send application data, or a fatal alert. */
void tls_server_send(tls_server_t *s, const void *data, size_t len);
void tls_server_alert(tls_server_t *s, unsigned char alert);
void tls_server_free(tls_server_t *s);

#endif /* TLS_SERVER_H */
