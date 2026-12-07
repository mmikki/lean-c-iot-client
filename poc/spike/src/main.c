/*
 * Spike: the event loop (architecture, section 4.1). Only poll() waits.
 *
 *   spike-client --port 8883 --ca FILE --module SO --key LABEL
 *                [--host 127.0.0.1] [--server-name localhost] [--token LABEL]
 *                [--pin-file FILE] [--tls 1.2|1.3] [--client-id ID]
 *                [--keep-alive 60] [--clean] [--publish-every 1000]
 *                [--buffer 1024] [--recv-chunk 0] [--ecc-max-ops 0]
 *                [--dns-server IP:PORT,...] [--dns-timeout MS] [--dns-tries N]
 *
 * --ecc-max-ops limits restartable ECC's work per handshake step (only in
 * a build with MBEDTLS_ECP_RESTARTABLE, config/trim-restartable).
 *
 * --host takes a name or an IPv4 address. A name is looked up with c-ares,
 * at the --dns-server servers if given, and otherwise as the system does.
 *
 * Every 200 ms it logs loop.stats: how many steps ran, and the longest step
 * since the last report and in which state it ran (EVT-8). SIGTERM stops it.
 */
#include <getopt.h>
#include <stdio.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "client.h"
#include "heap.h"
#include "log.h"
#include "platform.h"

#define STATS_EVERY_MS 200U

static volatile sig_atomic_t stopping;

static void on_sigterm(int sig)
{
    (void) sig;
    stopping = 1;
}

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000000u + (uint64_t) ts.tv_nsec / 1000u;
}

/* For p11.c's measurements (platform.h). */
uint64_t poc_now_us(void)
{
    return now_us();
}

/* The whole file, NUL-terminated, or NULL. The length includes the NUL. */
static unsigned char *read_file(const char *path, size_t *len)
{
    FILE *fp = fopen(path, "rb");
    unsigned char *buf = NULL;
    long size;

    if (fp == NULL) {
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) == 0 && (size = ftell(fp)) >= 0) {
        rewind(fp);
        buf = malloc((size_t) size + 1);
        if (buf != NULL && fread(buf, 1, (size_t) size, fp) != (size_t) size) {
            free(buf);
            buf = NULL;
        }
        if (buf != NULL) {
            buf[size] = '\0';
            *len = (size_t) size + 1;
        }
    }
    fclose(fp);
    return buf;
}

/* The PIN, without a trailing newline, or "" if the file can't be read. */
static void read_pin(const char *path, char *pin, size_t size)
{
    FILE *fp = fopen(path, "r");
    size_t n = fp ? fread(pin, 1, size - 1, fp) : 0;

    if (fp != NULL) {
        fclose(fp);
    }
    while (n > 0 && (pin[n - 1] == '\n' || pin[n - 1] == '\r')) {
        n--;
    }
    pin[n] = '\0';
}

static int usage(void)
{
    log_event("config.error", "\"message\":\"usage: see the comment at the top of src/main.c\"");
    return 2;
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        { "host", required_argument, NULL, 'h' },
        { "port", required_argument, NULL, 'p' },
        { "client-id", required_argument, NULL, 'i' },
        { "keep-alive", required_argument, NULL, 'k' },
        { "clean", no_argument, NULL, 'c' },
        { "publish-every", required_argument, NULL, 'e' },
        { "buffer", required_argument, NULL, 'b' },
        { "recv-chunk", required_argument, NULL, 'r' },
        { "server-name", required_argument, NULL, 'n' },
        { "ca", required_argument, NULL, 'a' },
        { "module", required_argument, NULL, 'm' },
        { "token", required_argument, NULL, 't' },
        { "key", required_argument, NULL, 'y' },
        { "pin-file", required_argument, NULL, 'f' },
        { "tls", required_argument, NULL, 'l' },
        { "dns-server", required_argument, NULL, 'd' },
        { "dns-timeout", required_argument, NULL, 'o' },
        { "dns-tries", required_argument, NULL, 'T' },
        { "ecc-max-ops", required_argument, NULL, 'E' },
        { NULL, 0, NULL, 0 },
    };
    static client_t client;
    client_config_t cfg = {
        .host = "127.0.0.1", .server_name = "localhost", .client_id = "spike",
        .keep_alive_s = 60, .publish_topic = "poc/out", .subscribe = "poc/in/#",
        .buffer_size = 1024, .identity = { .tls_max = "1.3" },
    };
    const char *ca_file = NULL, *pin_file = NULL;
    char pin[128] = "";
    client_state_t step_state, max_step_state = CLIENT_IDLE, max_step_state_all = CLIENT_IDLE;
    struct sigaction sa = { .sa_handler = on_sigterm };
    unsigned long steps = 0, steps_reported = 0;
    uint64_t max_step_us = 0, max_step_us_all = 0;
    uint32_t next_stats, next = 0;
    struct pollfd fds[1 + RESOLVER_MAX_FDS];
    size_t nfds = 0;
    int opt;

    while ((opt = getopt_long(argc, argv, "", options, NULL)) != -1) {
        switch (opt) {
        case 'h': cfg.host = optarg; break;
        case 'p': cfg.port = (uint16_t) atoi(optarg); break;
        case 'i': cfg.client_id = optarg; break;
        case 'k': cfg.keep_alive_s = (uint16_t) atoi(optarg); break;
        case 'c': cfg.clean_session = true; break;
        case 'e': cfg.publish_every_ms = (uint32_t) atol(optarg); break;
        case 'b': cfg.buffer_size = (size_t) atol(optarg); break;
        case 'r': cfg.recv_chunk = (size_t) atol(optarg); break;
        case 'n': cfg.server_name = optarg; break;
        case 'a': ca_file = optarg; break;
        case 'm': cfg.identity.module = optarg; break;
        case 't': cfg.identity.token = optarg; break;
        case 'y': cfg.identity.key = optarg; break;
        case 'f': pin_file = optarg; break;
        case 'l': cfg.identity.tls_max = optarg; break;
        case 'd': cfg.dns.servers = optarg; break;
        case 'o': cfg.dns.timeout_ms = (uint32_t) atol(optarg); break;
        case 'T': cfg.dns.tries = (uint32_t) atol(optarg); break;
        case 'E': cfg.identity.ecc_max_ops = (uint32_t) atol(optarg); break;
        default: return usage();
        }
    }
    if (cfg.port == 0 || ca_file == NULL || cfg.identity.module == NULL || cfg.identity.key == NULL) {
        return usage();
    }
    cfg.identity.ca = read_file(ca_file, &cfg.identity.ca_len);
    if (cfg.identity.ca == NULL) {
        log_event("config.error", "\"message\":\"cannot read the CA file\"");
        return 2;
    }
    if (pin_file != NULL) {
        read_pin(pin_file, pin, sizeof(pin));
        cfg.identity.pin = pin;
    }
    if (heap_install() != 0) {
        log_event("config.error", "\"message\":\"cannot count the heap\"");
        return 2;
    }
    sigaction(SIGTERM, &sa, NULL);   /* no SA_RESTART: poll() returns EINTR */
    sigaction(SIGINT, &sa, NULL);

    if (client_init(&client, &cfg, (uint32_t) (now_us() / 1000u)) != 0) {
        log_event("config.error", "\"message\":\"client_init failed\"");
        return 2;
    }
    memset(pin, 0, sizeof(pin));   /* the token has it now */
    log_event("client.started", "\"buffer\":%lu,\"tx_queue\":%d,\"recv_chunk\":%lu,\"sizeof_client\":%lu,"
              "\"heap_now\":%lu,\"heap_peak\":%lu,\"heap_allocs\":%lu",
              (unsigned long) cfg.buffer_size, SPIKE_TX_QUEUE_SIZE, (unsigned long) cfg.recv_chunk,
              (unsigned long) sizeof(client), (unsigned long) heap_stats().now,
              (unsigned long) heap_stats().peak, (unsigned long) heap_stats().allocs);
    {
        size_t dns_now, dns_peak, dns_allocs;
        resolver_heap(&dns_now, &dns_peak, &dns_allocs);
        log_event("resolver.started", "\"heap_now\":%lu,\"heap_peak\":%lu,\"heap_allocs\":%lu,\"largest\":%lu",
                  (unsigned long) dns_now, (unsigned long) dns_peak, (unsigned long) dns_allocs,
                  (unsigned long) resolver_heap_largest());
    }
    next_stats = (uint32_t) (now_us() / 1000u) + STATS_EVERY_MS;

    while (!stopping) {
        uint64_t start = now_us(), took;
        uint32_t now = (uint32_t) (start / 1000u);
        int32_t wait_ms;

        step_state = client.state;
        client_step(&client, now, fds, nfds, &next);
        took = now_us() - start;
        steps++;
        if (took > max_step_us) {
            max_step_us = took;
            max_step_state = step_state;
        }

        now = (uint32_t) (now_us() / 1000u);
        if ((int32_t) (now - next_stats) >= 0) {
            size_t dns_now, dns_peak, dns_allocs;
            resolver_heap(&dns_now, &dns_peak, &dns_allocs);
            if (max_step_us > max_step_us_all) {
                max_step_us_all = max_step_us;
                max_step_state_all = max_step_state;
            }
            log_event("loop.stats", "\"steps\":%lu,\"steps_since\":%lu,\"max_step_us\":%lu,"
                      "\"max_step_state\":\"%s\",\"max_step_us_all\":%lu,\"max_step_state_all\":\"%s\","
                      "\"state\":\"%s\",\"partial_packet_steps\":%lu,\"packets_in\":%lu,"
                      "\"dns_heap_now\":%lu,\"dns_heap_peak\":%lu,\"dns_heap_largest\":%lu",
                      steps, steps - steps_reported, (unsigned long) max_step_us,
                      client_state_name(max_step_state), (unsigned long) max_step_us_all,
                      client_state_name(max_step_state_all), client_state_name(client.state),
                      client.stats.steps_with_partial_packet, client.stats.packets_in,
                      (unsigned long) dns_now, (unsigned long) dns_peak, (unsigned long) resolver_heap_largest());
            steps_reported = steps;
            max_step_us = 0;
            next_stats = now + STATS_EVERY_MS;
        }
        if ((int32_t) (next_stats - next) < 0) {
            next = next_stats;
        }

        /* The only wait: the sockets, or the next deadline. poll() skips
         * an fd of -1. */
        wait_ms = (int32_t) (next - now);
        nfds = client_poll_fds(&client, fds, sizeof(fds) / sizeof(fds[0]));
        if (poll(fds, nfds, wait_ms > 0 ? wait_ms : 0) <= 0) {
            for (size_t i = 0; i < nfds; i++) {
                fds[i].revents = 0;
            }
        }
    }
    if (max_step_us > max_step_us_all) {
        max_step_us_all = max_step_us;
    }
    client_stop(&client, (uint32_t) (now_us() / 1000u));
    {
        heap_stats_t h = heap_stats();
        size_t dns_now, dns_peak, dns_allocs;
        resolver_heap(&dns_now, &dns_peak, &dns_allocs);
        log_event("client.stopped", "\"max_step_us\":%lu,\"heap_peak\":%lu,\"heap_leaked\":%lu,"
                  "\"heap_allocs\":%lu,\"dns_heap_peak\":%lu,\"dns_heap_leaked\":%lu",
                  (unsigned long) max_step_us_all, (unsigned long) h.peak, (unsigned long) h.now,
                  (unsigned long) h.allocs, (unsigned long) dns_peak, (unsigned long) dns_now);
    }
    return 0;
}
