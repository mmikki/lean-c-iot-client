/*
 * PoC-3, option C: the forwarder's up direction with its local leg on our
 * own client (local_leg.c, coreMQTT's codec), in the client's loop. The
 * same forwarder as fwd_proto.c, which runs libmosquitto, so test_leg.py
 * runs both; what differs:
 *
 * - end-to-end acknowledgement: a QoS 1 message is acknowledged to the
 *   local broker only when the cloud has acknowledged it. A crash of the
 *   forwarder loses nothing: the broker sends what is unacknowledged again;
 * - flow control by the protocol: CONNECT's Receive Maximum is the window,
 *   so the broker stops at `window` unacknowledged QoS 1 messages and
 *   queues the rest itself. The socket is always read, so QoS 0 keeps
 *   coming and is dropped here when it can't go on (FWD-16), instead of
 *   crowding the broker's queue (PoC-3 finding 13);
 * - a message the cloud didn't take (IOTC_PUB_FAILED) is published again;
 *   one taken while the local connection was gone is acknowledged when the
 *   broker sends it again after the reconnect;
 * - no heap, no blocking connect, no second MQTT stack, no OpenSSL.
 *
 * The local socket is this file's: the module would have it from the PAL
 * hook that fwd_proto.c needs too.
 *
 *   fwd-core --host H --port P --ca CA.der --module LIB.so --token LABEL --key LABEL
 *            [--pin-file F] [--session-expiry S] [--local PATH|IP:PORT] [--window N]
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <malloc.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "iotc/iotc.h"
#include "iotc_pal_linux.h"
#include "local_leg.h"
#include "resolver.h"

#define LOCAL_FILTER "cloud/out/#"
#define LOCAL_PREFIX "cloud/out/"
#define TOPIC_MAX 256
#define PAYLOAD_MAX 4096
#define WINDOW_MAX 64
#define SLOTS1 (2 * WINDOW_MAX)   /* a window, and one from a lost local session */
#define QOS0_SLOTS 4
#define STOP_MS 3000U
#define SESSION_EXPIRY_S (7U * 24U * 3600U)
#define LOCAL_READ_MAX 512U       /* a few small messages a read (local_read()) */

typedef enum { S_FREE, S_PENDING, S_INFLIGHT, S_OWED } slot_state_t;

typedef struct {
    slot_state_t state;
    uint32_t seq;          /* arrival order: pending ones go in this order */
    uint32_t cloud_id;     /* iotc_publish()'s id, in S_INFLIGHT */
    uint16_t local_id;     /* the local broker's packet id; 0: nothing to acknowledge */
    bool live;             /* delivered on the current local connection */
    uint16_t topic_len;
    size_t payload_len;
    char topic[TOPIC_MAX];
    uint8_t payload[PAYLOAD_MAX];
} slot_t;

static iotc_pal_t pal;
static iotc_t client;
static ll_t leg;
static int lsock = -1;
static bool lconnecting;
static volatile sig_atomic_t stop_asked;
static slot_t slots1[SLOTS1];
static struct { bool busy; uint32_t id; char topic[TOPIC_MAX]; uint8_t payload[PAYLOAD_MAX]; } slots0[QOS0_SLOTS];
static unsigned int window = 16;
static uint32_t seq;
static char cloud_prefix[64];
static size_t cloud_prefix_len;

static struct {
    unsigned long q1_forwarded, q1_acked, q1_refused, q1_failed, q1_overflow, q1_redelivered, q1_owed_acked;
    unsigned long q0_forwarded, q0_dropped;
    unsigned long local_connects, local_errors, most_unacked;
    size_t heap_before, heap_peak;
} st;

static size_t heap_used(void)
{
    return mallinfo2().uordblks;
}

static uint32_t now_ms(void)
{
    return pal_now_ms(&pal);
}

/* --- The local socket ------------------------------------------------------- */

static void local_close(ll_err_t why)
{
    if (lsock >= 0) {
        (void)close(lsock);
    }
    lsock = -1;
    lconnecting = false;
    if (why != LL_OK) {
        st.local_errors++;
    }
    if (leg.state != LL_IDLE) {
        ll_close(&leg, why);
    }
    for (unsigned int i = 0; i < SLOTS1; i++) {
        slots1[i].live = false;
    }
}

static void local_open(const char *local)
{
    struct sockaddr_storage sa;
    socklen_t len;
    const char *colon = strrchr(local, ':');

    memset(&sa, 0, sizeof(sa));
    if (local[0] == '/') {
        struct sockaddr_un *un = (struct sockaddr_un *)&sa;
        un->sun_family = AF_UNIX;
        (void)snprintf(un->sun_path, sizeof(un->sun_path), "%s", local);
        len = sizeof(*un);
    } else {
        struct sockaddr_in *in = (struct sockaddr_in *)&sa;
        char ip[64];
        if (colon == NULL) {
            return;
        }
        (void)snprintf(ip, sizeof(ip), "%.*s", (int)(colon - local), local);
        in->sin_family = AF_INET;
        in->sin_port = htons((uint16_t)atoi(colon + 1));
        if (inet_pton(AF_INET, ip, &in->sin_addr) != 1) {   /* numeric only: loopback, FWD-4 */
            return;
        }
        len = sizeof(*in);
    }
    lsock = socket(sa.ss_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (lsock < 0) {
        return;
    }
    if (connect(lsock, (struct sockaddr *)&sa, len) == 0) {
        (void)ll_open(&leg, now_ms());
    } else if (errno == EINPROGRESS || errno == EAGAIN) {
        lconnecting = true;
    } else {
        local_close(LL_OK);
    }
}

static void local_flush(void)
{
    size_t n;
    const uint8_t *p = ll_tx(&leg, &n);

    while (lsock >= 0 && !lconnecting && n != 0U) {
        ssize_t r = send(lsock, p, n, MSG_NOSIGNAL);
        if (r < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                local_close(LL_OK);
            }
            return;
        }
        ll_sent(&leg, (size_t)r);
        p = ll_tx(&leg, &n);
    }
}

/* One recv() a turn of the loop, so the client sends between reads and
 * frees the QoS 0 buffers (IOTC_PUB_SENT): draining the socket at once
 * dropped about 4% of QoS 0 in a steady stream. */
static void local_read(void)
{
    size_t room;
    uint8_t *buf = ll_rx_space(&leg, &room);
    ssize_t r = recv(lsock, buf, room < LOCAL_READ_MAX ? room : LOCAL_READ_MAX, 0);
    ll_err_t e;

    if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        return;
    }
    if (r <= 0) {
        local_close(LL_OK);
        return;
    }
    e = ll_received(&leg, (size_t)r, now_ms());
    if (e != LL_OK) {
        local_close(e);
        return;
    }
    if (leg.unacked > st.most_unacked) {
        st.most_unacked = leg.unacked;
    }
}

/* --- Forwarding ------------------------------------------------------------- */

static bool to_cloud_topic(const ll_msg_t *m, char *out, uint16_t *out_len)
{
    size_t plen = strlen(LOCAL_PREFIX);
    size_t rest;

    if (m->topic_len < plen || memcmp(m->topic, LOCAL_PREFIX, plen) != 0) {
        return false;
    }
    rest = m->topic_len - plen;
    if (cloud_prefix_len + rest >= TOPIC_MAX) {
        return false;
    }
    memcpy(out, cloud_prefix, cloud_prefix_len);
    memcpy(&out[cloud_prefix_len], &m->topic[plen], rest);
    out[cloud_prefix_len + rest] = '\0';
    *out_len = (uint16_t)(cloud_prefix_len + rest);
    return true;
}

static void ack_local(slot_t *s)
{
    if (s->live && ll_ack(&leg, s->local_id, now_ms()) == LL_OK) {
        s->state = S_FREE;
    } else if (s->local_id != 0U) {
        s->state = S_OWED;   /* acknowledged when the broker sends it again */
    } else {
        s->state = S_FREE;
    }
}

static void on_local_message(void *ctx, const ll_msg_t *m)
{
    slot_t *s = NULL;

    (void)ctx;
    if (m->qos == 0) {
        for (unsigned int i = 0; i < QOS0_SLOTS; i++) {
            if (!slots0[i].busy) {
                uint16_t tlen;
                iotc_msg_t out;
                if (iotc_state(&client) != IOTC_CONNECTED || m->payload_len > PAYLOAD_MAX ||
                    !to_cloud_topic(m, slots0[i].topic, &tlen)) {
                    break;
                }
                memcpy(slots0[i].payload, m->payload, m->payload_len);
                out = (iotc_msg_t){ .topic = slots0[i].topic, .topic_len = tlen, .payload = slots0[i].payload,
                                    .payload_len = m->payload_len, .qos = 0 };
                if (iotc_publish(&client, &out, &slots0[i].id) == IOTC_OK) {
                    slots0[i].busy = true;
                    st.q0_forwarded++;
                    return;
                }
                break;
            }
        }
        st.q0_dropped++;   /* FWD-16 */
        return;
    }
    /* Sent again after a reconnect: still here, or the cloud already has it. */
    for (unsigned int i = 0; i < SLOTS1; i++) {
        slot_t *o = &slots1[i];
        if (o->state != S_FREE && o->local_id == m->packet_id && !o->live) {
            o->live = true;
            st.q1_redelivered++;
            if (o->state == S_OWED) {
                st.q1_owed_acked++;
                o->state = S_INFLIGHT;   /* for ack_local() */
                ack_local(o);
            }
            return;
        }
    }
    for (unsigned int i = 0; i < SLOTS1 && s == NULL; i++) {
        if (slots1[i].state == S_FREE) {
            s = &slots1[i];
        }
    }
    if (s == NULL || m->payload_len > PAYLOAD_MAX || !to_cloud_topic(m, s->topic, &s->topic_len)) {
        st.q1_overflow++;   /* never acknowledged: the broker sends it again after a reconnect */
        return;
    }
    memcpy(s->payload, m->payload, m->payload_len);
    s->payload_len = m->payload_len;
    s->local_id = m->packet_id;
    s->live = true;
    s->seq = seq++;
    s->state = S_PENDING;
}

static void on_local_ready(void *ctx, bool session_present)
{
    (void)ctx;
    st.local_connects++;
    if (session_present) {
        return;
    }
    /* The broker lost the session: nothing it holds to acknowledge. */
    for (unsigned int i = 0; i < SLOTS1; i++) {
        slots1[i].local_id = 0;
        if (slots1[i].state == S_OWED) {
            slots1[i].state = S_FREE;
        }
    }
}

/* Hand the pending messages to the client, oldest first. */
static void publish_pending(void)
{
    while (iotc_state(&client) == IOTC_CONNECTED) {
        slot_t *s = NULL;
        iotc_msg_t out;

        for (unsigned int i = 0; i < SLOTS1; i++) {
            if (slots1[i].state == S_PENDING && (s == NULL || (int32_t)(slots1[i].seq - s->seq) < 0)) {
                s = &slots1[i];
            }
        }
        if (s == NULL) {
            return;
        }
        out = (iotc_msg_t){ .topic = s->topic, .topic_len = s->topic_len, .payload = s->payload,
                            .payload_len = s->payload_len, .qos = 1 };
        if (iotc_publish(&client, &out, &s->cloud_id) != IOTC_OK) {
            return;   /* full: when a slot frees */
        }
        s->state = S_INFLIGHT;
        st.q1_forwarded++;
    }
}

static void on_event(void *ctx, const iotc_event_t *e)
{
    (void)ctx;
    if (e->type != IOTC_EV_PUBLISHED) {
        return;
    }
    for (unsigned int i = 0; i < QOS0_SLOTS; i++) {
        if (slots0[i].busy && slots0[i].id == e->u.published.id) {
            slots0[i].busy = false;
            return;
        }
    }
    for (unsigned int i = 0; i < SLOTS1; i++) {
        slot_t *s = &slots1[i];
        if (s->state != S_INFLIGHT || s->cloud_id != e->u.published.id) {
            continue;
        }
        switch (e->u.published.result) {
        case IOTC_PUB_ACKNOWLEDGED: st.q1_acked++; ack_local(s); break;
        case IOTC_PUB_REFUSED: st.q1_refused++; ack_local(s); break;   /* the cloud won't take it, ever */
        default: st.q1_failed++; s->state = S_PENDING; break;         /* again, when connected */
        }
        return;
    }
}

/* --- The loop ----------------------------------------------------------------- */

/* pal_wait(), plus the local socket: the PAL hook the module needs. */
static void wait_all(uint32_t deadline_ms, unsigned int want)
{
    struct pollfd fds[3 + IOTC_PAL_DNS_FDS];
    nfds_t n = 0, li = 0;
    unsigned int dns;
    int32_t left = (int32_t)(deadline_ms - now_ms());
    size_t txn;
    uint64_t count;

    (void)ll_tx(&leg, &txn);
    fds[n++] = (struct pollfd){ .fd = pal.wake_fd, .events = POLLIN };
    if (pal.sock >= 0 && want != 0U) {
        fds[n++] = (struct pollfd){ .fd = pal.sock,
                                    .events = (short)(((want & IOTC_WAIT_READ) != 0U ? POLLIN : 0) |
                                                      ((want & IOTC_WAIT_WRITE) != 0U ? POLLOUT : 0)) };
    }
    if (lsock >= 0) {
        li = n;
        fds[n++] = (struct pollfd){ .fd = lsock, .events = (short)(POLLIN | (lconnecting || txn != 0U ? POLLOUT : 0)) };
    }
    dns = iotc_pal_dns_fds(&pal, &fds[n]);
    if (poll(fds, n + dns, iotc_pal_dns_timeout(&pal, left > 0 ? left : 0)) < 0) {
        return;
    }
    if (fds[0].revents != 0) {
        (void)read(pal.wake_fd, &count, sizeof(count));
    }
    iotc_pal_dns_process(&pal, &fds[n], dns);
    if (lsock >= 0 && fds[li].revents != 0) {
        if (lconnecting) {
            int err = 0;
            socklen_t el = sizeof(err);
            (void)getsockopt(lsock, SOL_SOCKET, SO_ERROR, &err, &el);
            if (err != 0) {
                local_close(LL_OK);
                return;
            }
            lconnecting = false;
            (void)ll_open(&leg, now_ms());
        } else if ((fds[li].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            local_read();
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
    ll_config_t lc;
    struct sigaction sa;
    const char *local = "127.0.0.1:1883";
    char pin[128] = "";
    uint32_t next = 0, lnext = 0, stop_by = 0, next_local_try = 0;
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
    cloud_prefix_len = strlen(cloud_prefix);

    lc = (ll_config_t){ .client_id = "iotc-forwarder", .filter = LOCAL_FILTER, .session_expiry_s = SESSION_EXPIRY_S,
                        .receive_max = (uint16_t)window, .keep_alive_s = 60, .on_message = on_local_message,
                        .on_ready = on_local_ready };
    ll_init(&leg, &lc);
    st.heap_before = heap_used();

    (void)fprintf(stderr, "{\"level\":\"info\",\"module\":\"app\",\"event\":\"fwd.started\",\"serial\":\"%s\","
                          "\"client_size\":%zu,\"window\":%u,\"slot_size\":%zu,\"leg_size\":%zu}\n",
                  iotc_serial(&client), sizeof(client), window, sizeof(slot_t), sizeof(leg));
    (void)iotc_connect(&client);

    for (;;) {
        uint32_t now = now_ms();
        size_t heap;

        if (stop_asked != 0 && !stopping) {
            stopping = true;
            stop_by = now + STOP_MS;
            if (leg.state != LL_IDLE) {
                (void)ll_disconnect(&leg);
                local_flush();
            }
            local_close(LL_OK);
            (void)iotc_disconnect(&client);
        }
        if (stopping && (iotc_state(&client) == IOTC_IDLE || (int32_t)(now - stop_by) >= 0)) {
            break;
        }
        if (!stopping && lsock < 0 && (int32_t)(now - next_local_try) >= 0) {
            local_open(local);
            next_local_try = now + 1000U;
        }
        publish_pending();
        (void)iotc_step(&client, now, &next);
        if (ll_tick(&leg, now, &lnext) != LL_OK && leg.state == LL_IDLE) {
            local_close(leg.error);
        }
        local_flush();
        if (lsock >= 0 && (int32_t)(lnext - next) < 0) {
            next = lnext;
        }
        wait_all(next, iotc_wait_for(&client));
        local_flush();
        heap = heap_used();
        if (heap > st.heap_peak) {
            st.heap_peak = heap;
        }
    }
    (void)fprintf(stderr,
                  "{\"level\":\"info\",\"module\":\"app\",\"event\":\"fwd.stats\",\"q1_forwarded\":%lu,"
                  "\"q1_acked\":%lu,\"q1_refused\":%lu,\"q1_failed\":%lu,\"q1_overflow\":%lu,"
                  "\"q1_redelivered\":%lu,\"q1_owed_acked\":%lu,\"q0_forwarded\":%lu,\"q0_dropped\":%lu,"
                  "\"local_connects\":%lu,\"local_errors\":%lu,\"most_unacked\":%lu,\"heap_before\":%zu,"
                  "\"heap_peak\":%zu}\n",
                  st.q1_forwarded, st.q1_acked, st.q1_refused, st.q1_failed, st.q1_overflow, st.q1_redelivered,
                  st.q1_owed_acked, st.q0_forwarded, st.q0_dropped, st.local_connects, st.local_errors,
                  st.most_unacked, st.heap_before, st.heap_peak);
    iotc_pal_linux_free(&pal);
    return 0;
}
