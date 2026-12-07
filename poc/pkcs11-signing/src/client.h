/*
 * PoC-1: the client, shared by the Linux and FreeRTOS builds.
 *
 * It opens the IDevID in the token, wraps the token key as a PSA built-in
 * key, does the TLS handshake on an already connected socket, sends a
 * minimal MQTT 3.1.1 CONNECT and reads the CONNACK. Every step is a JSON
 * log event (src/log.h).
 *
 * The platform provides the connected socket, as two blocking callbacks,
 * and poc_now_us() (src/platform.h). Blocking is fine here: making the
 * client non-blocking is PoC-2's question.
 */
#ifndef POC_CLIENT_H
#define POC_CLIENT_H

#include <stddef.h>

typedef struct {
    /* The token and the key in it. */
    const char *module;       /* PKCS#11 module path, or "builtin" */
    const char *token;        /* token label; NULL: the first slot */
    const char *key;          /* key label, and by default the certificate's */
    const char *cert_label;   /* NULL: key */
    const char *ca_label;     /* the issuing CA certificate; NULL: "<key>-ca" */
    const char *pin;          /* NULL if the token needs no login */

    /* TLS. */
    const unsigned char *ca;  /* trust anchors, PEM, NUL-terminated */
    size_t ca_len;            /* including the NUL */
    const char *tls;          /* "1.2" or "1.3": the highest version offered */
    const char *server_name;  /* checked against the server's certificate */

    /* MQTT. */
    const char *client_id;

    /* The connected socket. Both return bytes moved, or a negative value. */
    void *net;
    int (*send)(void *net, const unsigned char *buf, size_t len);
    int (*recv)(void *net, unsigned char *buf, size_t len);
} poc_client_config_t;

/* Returns 0 when the broker accepted the CONNECT, 1 otherwise. */
int poc_client_run(const poc_client_config_t *cfg);

#endif /* POC_CLIENT_H */
