/*
 * PoC-1: the Linux client. Parses the command line, connects the socket and
 * runs the shared client (src/client.c).
 *
 *   poc-client --host H --port P --ca FILE --module SO --token LABEL
 *              --key LABEL [--pin-file FILE] [--tls 1.2|1.3] [--client-id ID]
 *              [--server-name NAME]
 *
 * --module builtin selects the token linked into poc-client-reentrant.
 */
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

#include "client.h"
#include "log.h"
#include "platform.h"

typedef struct {
    const char *host, *port, *ca, *module, *token, *key, *pin_file;
    const char *tls, *client_id, *server_name;
} options_t;

uint64_t poc_now_us(void)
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

/* The whole file, NUL-terminated, or NULL. */
static unsigned char *read_file(const char *path, size_t *len)
{
    FILE *fp = fopen(path, "rb");
    unsigned char *buf;
    long size;

    if (fp == NULL || fseek(fp, 0, SEEK_END) != 0 || (size = ftell(fp)) < 0) {
        if (fp) fclose(fp);
        return NULL;
    }
    rewind(fp);
    buf = malloc((size_t) size + 1);
    if (buf != NULL && fread(buf, 1, (size_t) size, fp) != (size_t) size) {
        free(buf);
        buf = NULL;
    }
    fclose(fp);
    if (buf != NULL) {
        buf[size] = '\0';
        *len = (size_t) size + 1;
    }
    return buf;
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

static int net_send(void *ctx, const unsigned char *buf, size_t len)
{
    return (int) send(*(int *) ctx, buf, len, MSG_NOSIGNAL);
}

static int net_recv(void *ctx, unsigned char *buf, size_t len)
{
    return (int) recv(*(int *) ctx, buf, len, 0);
}

int main(int argc, char **argv)
{
    options_t o;
    poc_client_config_t cfg;
    char pin[128] = "";
    unsigned char *ca;
    size_t ca_len = 0;
    int fd, rc;

    if (parse(argc, argv, &o) != 0) {
        fprintf(stderr, "usage: see the comment at the top of src/main.c\n");
        return 2;
    }
    if (o.pin_file != NULL) {
        FILE *fp = fopen(o.pin_file, "r");
        size_t n = fp ? fread(pin, 1, sizeof(pin) - 1, fp) : 0;
        if (fp == NULL) {
            log_event("config.error", "\"what\":\"cannot read the PIN file\"");
            return 2;
        }
        fclose(fp);
        while (n > 0 && (pin[n - 1] == '\n' || pin[n - 1] == '\r')) {
            n--;
        }
        pin[n] = '\0';
    }
    ca = read_file(o.ca, &ca_len);
    if (ca == NULL) {
        log_event("config.error", "\"what\":\"cannot read the CA file\"");
        return 2;
    }

    fd = tcp_connect(o.host, o.port);
    if (fd < 0) {
        log_event("tcp.error", "\"errno\":%d", errno);
        free(ca);
        return 1;
    }

    memset(&cfg, 0, sizeof(cfg));
    cfg.module = o.module;
    cfg.token = o.token;
    cfg.key = o.key;
    cfg.pin = o.pin_file ? pin : NULL;
    cfg.ca = ca;
    cfg.ca_len = ca_len;
    cfg.tls = o.tls;
    cfg.server_name = o.server_name;
    cfg.client_id = o.client_id;
    cfg.net = &fd;
    cfg.send = net_send;
    cfg.recv = net_recv;
    rc = poc_client_run(&cfg);

    memset(pin, 0, sizeof(pin));
    close(fd);
    free(ca);
    return rc;
}
