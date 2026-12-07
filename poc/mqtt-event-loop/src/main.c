/*
 * PoC-2: the event loop (architecture, section 4.1). Only poll() waits.
 *
 *   poc-mqtt --port 1883 [--keep-alive 60] [--clean] [--publish-every 1000]
 *            [--buffer 1024] [--recv-chunk 0]
 *
 * Every 200 ms it logs loop.stats: how many steps ran, and the longest step
 * since the last report (EVT-8). SIGTERM stops it.
 */
#include <getopt.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "client.h"
#include "log.h"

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

static int usage(void)
{
    log_event("config.error", "\"message\":\"usage: poc-mqtt --port N [--host A] [--client-id ID]"
              " [--keep-alive S] [--clean] [--publish-every MS] [--buffer B] [--recv-chunk B]\"");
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
        { NULL, 0, NULL, 0 },
    };
    static client_t client;
    client_config_t cfg = {
        .host = "127.0.0.1", .client_id = "poc-mqtt", .keep_alive_s = 60,
        .publish_topic = "poc/out", .subscribe = "poc/in/#", .buffer_size = 1024,
    };
    struct sigaction sa = { .sa_handler = on_sigterm };
    unsigned long steps = 0, steps_reported = 0;
    uint64_t max_step_us = 0, max_step_us_all = 0;
    uint32_t next_stats, next = 0;
    short revents = 0;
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
        default: return usage();
        }
    }
    if (cfg.port == 0) {
        return usage();
    }
    sigaction(SIGTERM, &sa, NULL);   /* no SA_RESTART: poll() returns EINTR */
    sigaction(SIGINT, &sa, NULL);

    if (client_init(&client, &cfg, (uint32_t) (now_us() / 1000u)) != 0) {
        log_event("config.error", "\"message\":\"client_init failed\"");
        return 2;
    }
    log_event("client.started", "\"buffer\":%lu,\"tx_queue\":%d,\"recv_chunk\":%lu,\"sizeof_client\":%lu",
              (unsigned long) cfg.buffer_size, POC_TX_QUEUE_SIZE, (unsigned long) cfg.recv_chunk,
              (unsigned long) sizeof(client));
    next_stats = (uint32_t) (now_us() / 1000u) + STATS_EVERY_MS;

    while (!stopping) {
        uint64_t start = now_us(), took;
        uint32_t now = (uint32_t) (start / 1000u);
        struct pollfd pfd = { .fd = -1 };
        int32_t wait_ms;

        client_step(&client, now, revents, &next);
        took = now_us() - start;
        steps++;
        if (took > max_step_us) {
            max_step_us = took;
        }

        now = (uint32_t) (now_us() / 1000u);
        if ((int32_t) (now - next_stats) >= 0) {
            if (max_step_us > max_step_us_all) {
                max_step_us_all = max_step_us;
            }
            log_event("loop.stats", "\"steps\":%lu,\"steps_since\":%lu,\"max_step_us\":%lu,"
                      "\"max_step_us_all\":%lu,\"state\":\"%s\",\"partial_packet_steps\":%lu,"
                      "\"packets_in\":%lu",
                      steps, steps - steps_reported, (unsigned long) max_step_us,
                      (unsigned long) max_step_us_all, client_state_name(client.state),
                      client.stats.steps_with_partial_packet, client.stats.packets_in);
            steps_reported = steps;
            max_step_us = 0;
            next_stats = now + STATS_EVERY_MS;
        }
        if ((int32_t) (next_stats - next) < 0) {
            next = next_stats;
        }

        /* The only wait: the socket, or the next deadline. */
        wait_ms = (int32_t) (next - now);
        pfd.fd = client_poll_fd(&client, &pfd.events);
        revents = 0;
        if (poll(&pfd, pfd.fd >= 0 ? 1 : 0, wait_ms > 0 ? wait_ms : 0) > 0) {
            revents = pfd.revents;
        }
    }
    if (max_step_us > max_step_us_all) {
        max_step_us_all = max_step_us;
    }
    client_stop(&client, (uint32_t) (now_us() / 1000u));
    log_event("client.stopped", "\"max_step_us\":%lu", (unsigned long) max_step_us_all);
    return 0;
}
