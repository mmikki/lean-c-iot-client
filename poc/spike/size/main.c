/*
 * Code-size build only: a program that uses the client as the event loop
 * does (src/main.c), so the linker keeps what a device would.
 */
#include "client.h"

static client_t client;

int main(void)
{
    static const unsigned char ca[] = "-----BEGIN CERTIFICATE-----\n";
    client_config_t cfg = {
        .host = "broker", .port = 8883, .server_name = "broker", .client_id = "device",
        .keep_alive_s = 60, .publish_every_ms = 1000, .publish_topic = "out", .subscribe = "in/#",
        .buffer_size = 1024,
        .identity = { .module = "builtin", .key = "idevid", .ca = ca, .ca_len = sizeof(ca),
                      .tls_max = "1.3" },
    };
    struct pollfd fds[1 + RESOLVER_MAX_FDS];
    size_t nfds = 0;
    uint32_t now = 0, next = 0;

    if (client_init(&client, &cfg, now) != 0) {
        return 1;
    }
    for (unsigned i = 0; i < 1000000U; i++) {
        client_step(&client, now, fds, nfds, &next);
        nfds = client_poll_fds(&client, fds, sizeof(fds) / sizeof(fds[0]));
        now = next;
    }
    client_stop(&client, now);
    return 0;
}
