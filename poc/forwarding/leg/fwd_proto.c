/*
 * PoC-3, question 3: the forwarder's local leg on libmosquitto, in the
 * client's loop. A forwarder for the up direction only, as designed in
 * architecture section 11.3, minus what question 3 doesn't need (rules
 * beyond one prefix, the local disconnect in a long stall, the session
 * check, diagnostics):
 *
 * - the cloud leg is the real client (iotc), with its IDevID in a token;
 * - the local leg is libmosquitto 2.0 with its external loop, MQTT 5, a
 *   persistent session, subscribed to cloud/out/# with QoS 1;
 * - one loop and one poll(): the PAL's own descriptors (its wake eventfd,
 *   the client's socket, c-ares's) and libmosquitto's socket. The Linux PAL
 *   has no hook for another descriptor yet, so this file waits itself, with
 *   the PAL's fields and resolver.h: the hook the module needs;
 * - cloud/out/X goes to d2c/{serial}/fwd/X at the QoS it came with. A QoS 1
 *   message takes one of `window` slots until its IOTC_EV_PUBLISHED, as
 *   iotc_publish() keeps the message by reference. QoS 0 needs its buffers
 *   until IOTC_EV_PUBLISHED too (IOTC_PUB_SENT), so it has a small pool of
 *   its own; with none free, or while stalled, it is dropped;
 * - stalled (no free QoS 1 slot, or the client not connected): the
 *   libmosquitto socket isn't read.
 *
 * On SIGTERM it prints one JSON line, "fwd.stats", with its counters and
 * the heap that libmosquitto took (mallinfo2), then exits.
 *
 *   fwd-proto --host H --port P --ca CA.der --module LIB.so --token LABEL --key LABEL
 *             [--pin-file F] [--session-expiry S] [--local PATH|HOST:PORT] [--window N]
 */
#include <getopt.h>
#include <malloc.h>
#include <mosquitto.h>
#include <mqtt_protocol.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "iotc/iotc.h"
#include "iotc_pal_linux.h"
#include "resolver.h"

#define LOCAL_PREFIX "cloud/out/"
#define TOPIC_MAX 256
#define PAYLOAD_MAX 4096
#define WINDOW_MAX 64
#define QOS0_SLOTS 4
#define STOP_MS 3000U
#define MOSQ_TICK_MS 100U       /* mosquitto_loop_misc()'s keep-alive work */

typedef struct {
    bool busy;
    uint32_t id;
    char topic[TOPIC_MAX];
    uint8_t payload[PAYLOAD_MAX];
} slot_t;

static iotc_pal_t pal;
static iotc_t client;
static struct mosquitto *mosq;
static volatile sig_atomic_t stop_asked;
static slot_t slots1[WINDOW_MAX];
static slot_t slots0[QOS0_SLOTS];
static unsigned int window = 16;
static char cloud_prefix[64];
static bool local_connected;

static struct {
    unsigned long q1_forwarded, q1_acked, q1_refused, q1_failed, q1_overflow;
    unsigned long q0_forwarded, q0_dropped;
    unsigned long reads, most_per_read, local_connects;
    size_t heap_before, heap_after_connect, heap_peak;
} st;

static unsigned long per_read;

static size_t heap_used(void)
{
    return mallinfo2().uordblks;
}

static slot_t *free_slot(slot_t *pool, unsigned int n)
{
    for (unsigned int i = 0; i < n; i++) {
        if (!pool[i].busy) {
            return &pool[i];
        }
    }
    return NULL;
}

static bool stalled(void)
{
    return iotc_state(&client) != IOTC_CONNECTED || free_slot(slots1, window) == NULL;
}

/* libmosquitto's callback, inside mosquitto_loop_read(). The message is
 * already acknowledged to the local broker, or will be at the next write. */
static void on_local_message(struct mosquitto *m, void *ctx, const struct mosquitto_message *msg)
{
    size_t plen = strlen(LOCAL_PREFIX);
    slot_t *s;
    iotc_msg_t out;
    iotc_status_t status;
    int n;

    (void)m;
    (void)ctx;
    per_read++;
    if (strncmp(msg->topic, LOCAL_PREFIX, plen) != 0 || msg->payloadlen > PAYLOAD_MAX) {
        return;
    }
    if (msg->qos == 0) {
        s = stalled() ? NULL : free_slot(slots0, QOS0_SLOTS);
        if (s == NULL) {
            st.q0_dropped++;   /* FWD-16 */
            return;
        }
    } else {
        s = free_slot(slots1, window);
        if (s == NULL) {
            /* Read past the window: libmosquitto delivered more than one
             * message in one read. This is lost (FWD-15). */
            st.q1_overflow++;
            return;
        }
    }
    n = snprintf(s->topic, sizeof(s->topic), "%s%s", cloud_prefix, msg->topic + plen);
    if (n < 0 || (size_t)n >= sizeof(s->topic)) {
        return;
    }
    memcpy(s->payload, msg->payload, (size_t)msg->payloadlen);
    out = (iotc_msg_t){ .topic = s->topic, .topic_len = (uint16_t)n, .payload = s->payload,
                        .payload_len = (size_t)msg->payloadlen, .qos = msg->qos == 0 ? 0 : 1 };
    status = iotc_publish(&client, &out, &s->id);
    if (status != IOTC_OK) {
        if (msg->qos != 0) {
            st.q1_overflow++;   /* IOTC_E_FULL: the client's slots are fewer than the window */
        } else {
            st.q0_dropped++;
        }
        return;
    }
    s->busy = true;
    if (msg->qos == 0) {
        st.q0_forwarded++;
    } else {
        st.q1_forwarded++;
    }
}

static void on_local_connect(struct mosquitto *m, void *ctx, int rc, int flags, const mosquitto_property *p)
{
    (void)ctx;
    (void)p;
    if (rc != 0) {
        return;
    }
    local_connected = true;
    st.local_connects++;
    if ((flags & 1) == 0) {   /* no session present: subscribe (finding 8) */
        (void)mosquitto_subscribe_v5(m, NULL, LOCAL_PREFIX "#", 1, 0, NULL);
    }
}

static void on_local_disconnect(struct mosquitto *m, void *ctx, int rc)
{
    (void)m;
    (void)ctx;
    (void)rc;
    local_connected = false;
}

static void release(slot_t *pool, unsigned int n, uint32_t id)
{
    for (unsigned int i = 0; i < n; i++) {
        if (pool[i].busy && pool[i].id == id) {
            pool[i].busy = false;
        }
    }
}

static void on_event(void *ctx, const iotc_event_t *e)
{
    (void)ctx;
    if (e->type != IOTC_EV_PUBLISHED) {
        return;
    }
    switch (e->u.published.result) {
    case IOTC_PUB_ACKNOWLEDGED: st.q1_acked++; break;
    case IOTC_PUB_REFUSED: st.q1_refused++; break;
    case IOTC_PUB_FAILED: st.q1_failed++; break;
    default: break;
    }
    release(slots1, window, e->u.published.id);
    release(slots0, QOS0_SLOTS, e->u.published.id);
}

static int local_connect(const char *local)
{
    mosquitto_property *props = NULL;
    char host[128];
    const char *colon = strrchr(local, ':');
    int port = 0;
    int rc;

    if (local[0] == '/') {           /* a Unix socket: port 0 */
        (void)snprintf(host, sizeof(host), "%s", local);
    } else if (colon != NULL) {
        (void)snprintf(host, sizeof(host), "%.*s", (int)(colon - local), local);
        port = atoi(colon + 1);
    } else {
        return MOSQ_ERR_INVAL;
    }
    (void)mosquitto_property_add_int32(&props, MQTT_PROP_SESSION_EXPIRY_INTERVAL, 7U * 24U * 3600U);
    /* Blocking: libmosquitto 2.0 has no asynchronous MQTT 5 connect. To a
     * Unix socket or loopback, it returns at once. */
    rc = mosquitto_connect_bind_v5(mosq, host, port, 60, NULL, props);
    mosquitto_property_free_all(&props);
    return rc;
}

/* pal_wait(), plus libmosquitto's socket. */
static void wait_all(uint32_t deadline_ms, unsigned int want, bool read_local)
{
    struct pollfd fds[3 + IOTC_PAL_DNS_FDS];
    nfds_t n = 0;
    unsigned int dns;
    int32_t left = (int32_t)(deadline_ms - pal_now_ms(&pal));
    int ms = left > 0 ? left : 0;
    int msock = mosquitto_socket(mosq);
    nfds_t mi = 0;
    uint64_t count;

    if (ms > (int)MOSQ_TICK_MS) {
        ms = (int)MOSQ_TICK_MS;
    }
    fds[n++] = (struct pollfd){ .fd = pal.wake_fd, .events = POLLIN };
    if (pal.sock >= 0 && want != 0U) {
        fds[n++] = (struct pollfd){ .fd = pal.sock,
                                    .events = (short)(((want & IOTC_WAIT_READ) != 0U ? POLLIN : 0) |
                                                      ((want & IOTC_WAIT_WRITE) != 0U ? POLLOUT : 0)) };
    }
    if (msock >= 0) {
        mi = n;
        fds[n++] = (struct pollfd){ .fd = msock, .events = (short)((read_local ? POLLIN : 0) |
                                                                    (mosquitto_want_write(mosq) ? POLLOUT : 0)) };
    }
    dns = iotc_pal_dns_fds(&pal, &fds[n]);
    if (poll(fds, n + dns, iotc_pal_dns_timeout(&pal, ms)) < 0) {
        return;
    }
    if (fds[0].revents != 0) {
        (void)read(pal.wake_fd, &count, sizeof(count));
    }
    iotc_pal_dns_process(&pal, &fds[n], dns);
    if (msock >= 0) {
        if ((fds[mi].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            per_read = 0;
            (void)mosquitto_loop_read(mosq, 1);
            st.reads++;
            if (per_read > st.most_per_read) {
                st.most_per_read = per_read;
            }
        }
        if ((fds[mi].revents & POLLOUT) != 0) {
            (void)mosquitto_loop_write(mosq, 1);
        }
    }
}

static void on_signal(int sig)
{
    (void)sig;
    stop_asked = 1;
    pal_wake(&pal);
}

static bool read_file(const char *path, uint8_t **buf, size_t *len)
{
    FILE *f = fopen(path, "rb");
    long n;

    if (f == NULL || fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET) != 0) {
        if (f != NULL) {
            (void)fclose(f);
        }
        return false;
    }
    *buf = malloc((size_t)n);
    *len = *buf != NULL ? fread(*buf, 1, (size_t)n, f) : 0U;
    (void)fclose(f);
    return *len == (size_t)n;
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        { "host", required_argument, NULL, 'h' }, { "port", required_argument, NULL, 'p' },
        { "ca", required_argument, NULL, 'a' }, { "module", required_argument, NULL, 'm' },
        { "token", required_argument, NULL, 't' }, { "key", required_argument, NULL, 'k' },
        { "pin-file", required_argument, NULL, 'f' }, { "session-expiry", required_argument, NULL, 'x' },
        { "local", required_argument, NULL, 'l' }, { "window", required_argument, NULL, 'w' },
        { NULL, 0, NULL, 0 },
    };
    static iotc_blob_t anchor;
    iotc_pal_linux_config_t pc;
    iotc_config_t cfg;
    struct sigaction sa;
    const char *local = "127.0.0.1:1883";
    char pin[128] = "";
    uint32_t next = 0, stop_by = 0, next_local_try = 0;
    bool stopping = false;
    int opt;

    memset(&pc, 0, sizeof(pc));
    memset(&cfg, 0, sizeof(cfg));
    cfg.keep_alive_s = 60;
    cfg.trust.anchors = &anchor;
    cfg.on_event = on_event;
    while ((opt = getopt_long(argc, argv, "", options, NULL)) != -1) {
        switch (opt) {
        case 'h': cfg.host = optarg; break;
        case 'p': cfg.port = (uint16_t)atoi(optarg); break;
        case 'a':
            if (!read_file(optarg, (uint8_t **)&anchor.data, &anchor.len)) {
                return 2;
            }
            cfg.trust.n_anchors = 1;
            break;
        case 'm': cfg.identity.module_path = optarg; break;
        case 't': cfg.identity.token_label = optarg; break;
        case 'k': cfg.identity.key_label = optarg; break;
        case 'f': {
            FILE *f = fopen(optarg, "r");
            size_t n = f != NULL ? fread(pin, 1, sizeof(pin) - 1U, f) : 0U;

            if (f != NULL) {
                (void)fclose(f);
            }
            while (n > 0U && (pin[n - 1U] == '\n' || pin[n - 1U] == '\r')) {
                n--;
            }
            pin[n] = '\0';
            cfg.identity.pin = pin;
            break;
        }
        case 'x': cfg.session_expiry_s = (uint32_t)atol(optarg); break;
        case 'l': local = optarg; break;
        case 'w': window = (unsigned int)atoi(optarg); break;
        default: return 2;
        }
    }
    if (cfg.host == NULL || cfg.port == 0U || cfg.trust.n_anchors == 0U || window == 0U || window > WINDOW_MAX) {
        return 2;
    }
    if (iotc_pal_linux_init(&pal, &pc) != IOTC_OK || iotc_init(&client, &cfg, &pal) != IOTC_OK) {
        return 1;
    }
    memset(pin, 0, sizeof(pin));
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    (void)sigaction(SIGTERM, &sa, NULL);
    (void)sigaction(SIGINT, &sa, NULL);
    (void)snprintf(cloud_prefix, sizeof(cloud_prefix), "d2c/%s/fwd/", iotc_serial(&client));

    st.heap_before = heap_used();
    (void)mosquitto_lib_init();
    mosq = mosquitto_new("iotc-forwarder", false, NULL);
    if (mosq == NULL) {
        return 1;
    }
    (void)mosquitto_int_option(mosq, MOSQ_OPT_PROTOCOL_VERSION, MQTT_PROTOCOL_V5);
    mosquitto_connect_v5_callback_set(mosq, on_local_connect);
    mosquitto_disconnect_callback_set(mosq, on_local_disconnect);
    mosquitto_message_callback_set(mosq, on_local_message);

    (void)fprintf(stderr, "{\"level\":\"info\",\"module\":\"app\",\"event\":\"fwd.started\",\"serial\":\"%s\","
                          "\"client_size\":%zu,\"window\":%u,\"slot_size\":%zu}\n",
                  iotc_serial(&client), sizeof(client), window, sizeof(slot_t));
    (void)iotc_connect(&client);

    for (;;) {
        uint32_t now = pal_now_ms(&pal);
        size_t heap;

        if (stop_asked != 0 && !stopping) {
            stopping = true;
            stop_by = now + STOP_MS;
            (void)mosquitto_disconnect(mosq);
            (void)iotc_disconnect(&client);
        }
        if (stopping && (iotc_state(&client) == IOTC_IDLE || (int32_t)(now - stop_by) >= 0)) {
            break;
        }
        if (!stopping && !local_connected && (int32_t)(now - next_local_try) >= 0) {
            if (mosquitto_socket(mosq) < 0 ? local_connect(local) == MOSQ_ERR_SUCCESS
                                           : mosquitto_reconnect(mosq) == MOSQ_ERR_SUCCESS) {
                if (st.heap_after_connect == 0U) {
                    st.heap_after_connect = heap_used();
                }
            }
            next_local_try = now + 1000U;
        }
        (void)iotc_step(&client, now, &next);
        (void)mosquitto_loop_misc(mosq);
        /* Read while the local leg connects (its CONNACK), and while not stalled. */
        wait_all(next, iotc_wait_for(&client), !local_connected || (!stalled() && !stopping));
        heap = heap_used();
        if (heap > st.heap_peak) {
            st.heap_peak = heap;
        }
    }
    (void)fprintf(stderr,
                  "{\"level\":\"info\",\"module\":\"app\",\"event\":\"fwd.stats\",\"q1_forwarded\":%lu,"
                  "\"q1_acked\":%lu,\"q1_refused\":%lu,\"q1_failed\":%lu,\"q1_overflow\":%lu,"
                  "\"q0_forwarded\":%lu,\"q0_dropped\":%lu,\"reads\":%lu,\"most_per_read\":%lu,"
                  "\"local_connects\":%lu,\"heap_before\":%zu,\"heap_after_connect\":%zu,\"heap_peak\":%zu}\n",
                  st.q1_forwarded, st.q1_acked, st.q1_refused, st.q1_failed, st.q1_overflow, st.q0_forwarded,
                  st.q0_dropped, st.reads, st.most_per_read, st.local_connects, st.heap_before,
                  st.heap_after_connect, st.heap_peak);
    mosquitto_destroy(mosq);
    (void)mosquitto_lib_cleanup();
    iotc_pal_linux_free(&pal);
    return 0;
}
