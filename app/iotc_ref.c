/*
 * The reference application (docs/api-design.md, sections 14 and 25): the
 * client on the Linux PAL, as a product uses it, and what the system tests
 * start (tests/system). Two binaries, one for each configuration model
 * (app/ref.h): iotc-ref, reconciled, the default, and iotc-ref-simple, for
 * teaching; this file is what they share.
 *
 *   iotc-ref --host NAME --port N --ca FILE.der [--ca FILE.der ...]
 *            [--server-name NAME ...] --module LIB.so --token LABEL --key LABEL [--pin-file FILE]
 *            [--client-id ID] [--profile generic|aws] [--keep-alive S, 300]
 *            [--clean] [--session-expiry S] [--publish-every MS] [--qos 0|1]
 *            [--backoff-base MS] [--backoff-max MS] [--backoff-refused MS]
 *            [--backoff-refused-max MS] [--fallback-span-ms MS]
 *            [--storage-retry-ms MS]
 *            [--dns-server IP:PORT,...] [--dns-timeout MS] [--dns-tries N]
 *            [--model NAME] [--register] [--reg-ack-timeout MS]
 *            [--telemetry-serial SERIAL] [--command-serial SERIAL]
 *            [--forwarder FILE] [--site-dir DIR] [--will TOPIC]
 *            [--proxy HOST:PORT] [--proxy-auth-file FILE] [--state-dir DIR]
 *            [--io sim] [--io-fail-every N] [--update-socket PATH]
 *            [--monitor-check S] [--monitor-record PATH] [--health]
 *            [--modem DEVICE] [--publish-limit MESSAGES[,BYTES]]
 *            [--orders-every S] [--change-every-ms MS]
 *
 * With the IDevID's serialNumber as {serial}, it:
 * - publishes {"seq":N} to d2c/{serial}/telemetry while connected, at --qos
 *   (1 by default): without --register, every --publish-every ms; with it,
 *   as the cloud's telemetry domain says;
 * - subscribes to c2d/{serial}/cmd at QoS 1, and answers each command on
 *   d2c/{serial}/reply, at QoS 1: ping, with its uptime, the LED, with
 *   --io, and a refusal of any other (app/ref_commands.h);
 * - subscribes to c2d/{serial}/maint at QoS 1, marked for maintenance: with
 *   --register, these messages pass while the cloud holds the device, and
 *   nothing else does (REG-15). An order to restart (app/ref_maint.h) is
 *   done once: the LED off, the order's ID kept, DISCONNECT, and exit code
 *   3, on which app/linux/iotc-ref.service reboots the system. The next
 *   registration says so: "last_order" in the application's section, and
 *   the reason "reset". Each order logs app.maintenance. Without
 *   --register none is carried out;
 * - on SIGTERM or SIGINT, switches the LED off, disconnects (DISCONNECT, then close_notify) and
 *   exits 0, waiting at most 3 s;
 * - feeds systemd's watchdog for the service, if it has one, from its main
 *   loop (app/linux/ref_notify.h).
 *
 * --io sim gives it simulated sensors, a button and an LED (app/ref_io.h):
 * the telemetry then has its readings, and each press of the button goes to
 * d2c/{serial}/event. Every --io-fail-every-th temperature reading fails.
 * A device the cloud holds or refuses switches its LED off.
 *
 * With --register, the registration module and the binary's configuration
 * model (REG-1; api-design.md, sections 15 and 25): an application
 * section, "app": {"version": ...}, and a configuration domain of its own,
 * "telemetry", with "enabled" and "interval_s" (app/ref_recon.c,
 * app/ref_simple.c). Telemetry is a capability, so it is off until the
 * cloud enables it, {"enabled": true, "interval_s": N}, and
 * --publish-every is refused (CFG-10; api-design.md, section 22). Each
 * connection registers first, and until the cloud has stored the
 * registration, every publish, such as a command's reply, fails at once
 * with IOTC_E_GATED (REG-8), which the application logs. Without
 * --register, a product without the module. --reg-ack-timeout sets the
 * first wait for the cloud's acknowledgement (10 s by default).
 *
 * --server-name NAME is a name the broker's certificate may have, instead of
 * --host's: up to 4, for gateways that share an address (TLS-12).
 *
 * --will TOPIC sets a will (MQTT-9): "offline", at QoS 1, not retained,
 * which the server publishes to TOPIC if the connection ends without a
 * DISCONNECT, as when the process is killed.
 *
 * --proxy connects through an HTTP CONNECT proxy (CONN-8), and
 * --proxy-auth-file gives its Basic credentials, "user:password" on the
 * file's first line, kept off the command line as the PIN is.
 *
 * --state-dir DIR is the PAL's storage, which keeps the configuration
 * domains the device applies, and applies them again at the next start:
 * the reconciled model needs it with --register.
 *
 * --update-socket PATH takes orders to update the system (app/ref_maint.h),
 * and hands them to iotc-update (app/linux/iotc_update.c), whose socket this
 * is. The registration's application section has what became of the last
 * one, "update"; when that changes, the client connects again, to register it.
 * Of a system on trial it tells iotc-update that it works, once the
 * registration is answered and maintenance is subscribed to: then it can be
 * updated again (docs/api-design.md, section 38).
 *
 * --orders-every S: after the first three, an order to restart, and one to
 * update, is taken each S seconds, instead of each hour and each 6 hours
 * (app/ref_maint.h). For tests. The cloud can't set it.
 *
 * --change-every-ms MS: after a domain's first 20 changes, one is taken each
 * MS, instead of each 10 minutes (CMD-4). The same.
 *
 * --monitor-check S asks the cloud every S seconds whether it still hears
 * the device: {"id":"5f3a90c1"} on d2c/{serial}/check, answered with the same on
 * c2d/{serial}/check/ack (app/ref_monitor.h). It leaves the time of the last answer
 * for iotc-monitor (app/linux/iotc_monitor.c), which restarts what is silent
 * for days, and whose record --monitor-record names: after such a restart the
 * registration's application section has it, "monitor". Needs --register
 * (docs/api-design.md, section 39).
 *
 * --health adds the health report (iotc_health.h; docs/health-report.md),
 * each hour on d2c/{serial}/health. Its work is the telemetry messages due,
 * and those with every reading in them; a sensor that fails is its problem
 * "sensor_read". With --register, the cloud's reconciled "health" domain
 * sets the interval. --modem DEVICE adds the connection and the modem to it:
 * an example driver (app/ref_modem.h) watches a Quectel BG95 on that serial
 * port, as if it carried the client's connection, which still goes over the
 * computer's own network.
 *
 * --telemetry-serial publishes telemetry, and --command-serial subscribes to
 * commands, under another serial number than the device's own, for the
 * tests of a server that refuses it.
 *
 * --forwarder FILE adds the forwarding module (FWD-1; api-design.md,
 * section 18), to iotc-ref in a build with IOTC_FWD (the fwd preset, whose
 * client sizes hold its defaults): its local file (FWD-33,
 * api/schemas/fwd-local.schema.json) gives the local broker and the memory,
 * and the rules without --register. With --register, the cloud's
 * reconciled "fwd" domain gives the rules, and nothing is forwarded until
 * it has; rules in the file are refused (FWD-31, CFG-10). On exit it logs
 * app.fwd_stats.
 *
 * --site-dir DIR is for the gateway of a site whose devices connect to its
 * local broker (docs/site-contract.md, a draft), with --register and
 * --forwarder. It adds two reconciled domains, "site" and "readings", and
 * leaves each content that the cloud sends in DIR, as site.cbor and
 * readings.cbor, for the programs that carry it out (app/linux/ref_site.h).
 *
 * Trust anchors are DER files. The PIN comes from a file, never the command
 * line (LOG-4). Everything on stderr is a JSON line: the client's log events
 * (docs/log-events.md) and the application's own, "app.*", which
 * tiny-test-harness reads as the device's structured log. Exits 2 when the
 * configuration is wrong, and 1 when iotc_init() refuses it.
 */
#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "iotc/iotc.h"
#include "iotc/iotc_reg.h"
#include "iotc_pal_linux.h"
#include "ref.h"
#include "ref_commands.h"
#include "ref_maint.h"
#include "ref_monitor.h"
#include "linux/ref_heard.h"
#include "linux/ref_tty.h"
#include "linux/ref_update.h"
#include "linux/ref_notify.h"
#ifdef IOTC_REF_FWD
#include "iotc/iotc_fwd_linux.h"
#include "iotc_log_names.h"
#endif

#define MAX_ANCHORS 4
#define MAX_NAMES 4
#define SLOTS 8                 /* messages the client holds at once (API-5) */
#define PAYLOAD_MAX 256
#define STOP_MS 3000U
#define EXIT_RESTART 3          /* ordered to restart: app/linux/iotc-ref.service reboots */
#ifndef APP_VERSION             /* the tests of an update build another */
#define APP_VERSION "1.0.0"     /* the application's own, for its section */
#endif

#if REF_REPLIES_WAITING >= IOTC_QOS1_SLOTS
#error "the replies would leave the telemetry no place (app/ref_commands.h)"
#endif

static iotc_pal_t pal;
iotc_t client;
static volatile sig_atomic_t stop_asked;

/* A message's buffers, the application's until its IOTC_EV_PUBLISHED. */
typedef struct {
    bool busy;
    bool reply;                 /* to a command */
    uint32_t id;
    uint8_t payload[PAYLOAD_MAX];
} slot_t;

static slot_t slots[SLOTS];
static char telemetry_topic[96];
static char reply_topic[96];
static char cmd_topic[96];
static iotc_sub_t cmd_sub;
static char maint_topic[96];
static iotc_sub_t maint_sub;   /* while_held: a held device's maintenance (REG-15) */
/* The device's sensors, button and LED (ref_io.h): NULL without --io. */
static const ref_io_t *io;
static ref_io_t sim_table;
static ref_io_sim_t sim;
static ref_button_t button;
static ref_maint_t maint;
static ref_update_t update;
static bool maint_subscribed;   /* since the start */
static bool reg_answered;       /* on this connection: stored or hold */
static bool register_again;     /* the update's result changed */
static upd_record_t registered; /* the update, as the last registration had it */
static ref_check_state_t check;         /* --monitor-check: does the cloud still answer? */
static ref_monitor_rec_t monitored;     /* iotc-monitor's restarts, until an answer */
static char check_topic[96];
static char check_ack_topic[96];
static iotc_sub_t check_sub;
static bool registering;
static bool gate_open;   /* no registration, or the cloud has stored it (REG-8) */
static char event_topic[96];
static uint8_t qos = 1;
static uint32_t seq;
uint32_t every;                 /* ms between telemetry publishes; 0: none */
uint32_t fallback_span_ms;      /* 0: the reconciled model's default */
uint32_t storage_retry_ms;      /* the same */
uint32_t change_every_ms;       /* the same */
static iotc_reg_t reg;
static uint32_t reg_ack_timeout_ms;    /* 0: the module's default */
#ifdef IOTC_REF_FWD
static iotc_fwd_t fwd;
static iotc_fwd_linux_t fwd_sock;
static iotc_fwd_transport_t fwd_transport;
static char fwd_file[65536];            /* the local file, and the strings its configuration keeps */
static iotc_fwd_config_t fwd_cfg;       /* from the local file */
static iotc_json_t fwd_rules;           /* its fwd member: the rules, without the registration module */
static void *fwd_memory;
#endif
static const char *forwarder;           /* --forwarder FILE */
const char *site_dir;                   /* --site-dir DIR */
static iotc_health_t health_module;
iotc_health_t *health;                  /* --health; NULL without */
static iotc_health_modem_t modem;       /* --modem */

/* --- The application's log lines ----------------------------------------------- */

/* One JSON line on stderr: {"level":...,"module":"app","event":"app.<name>", then fields,
 * already JSON. */
/* The fields of one app event: the longest, app.fwd_stats, is checked to
 * fit below. A line cut short would break the log contract. */
#define APP_LOG_BODY 1024U

/* The line, with what comes before the fields: within the 4096 bytes a
 * pipe takes in one write. */
#define APP_LOG_LINE (APP_LOG_BODY + 128U)
typedef char app_log_line_fits_a_pipe[APP_LOG_LINE <= 4096U ? 1 : -1];

void app_log(const char *level, const char *event, const char *fields, ...)
{
    char body[APP_LOG_BODY];
    char line[APP_LOG_LINE];
    va_list ap;
    int n;

    va_start(ap, fields);
    (void)vsnprintf(body, sizeof(body), fields, ap);
    va_end(ap);
    n = snprintf(line, sizeof(line), "{\"level\":\"%s\",\"module\":\"app\",\"event\":\"app.%s\"%s%s}\n", level,
                 event, body[0] != '\0' ? "," : "", body);
    if (n <= 0 || (size_t)n >= sizeof(line)) {
        return;   /* never a line cut short: it would break the log contract */
    }
    /* One write, as the PAL's own lines: stdio writes an unbuffered stream in
     * pieces of 128 bytes, so a process killed between two of them left a
     * line cut short. */
    /* Again if a signal, such as SIGTERM, ended it before it had begun. */
    while (write(STDERR_FILENO, line, (size_t)n) < 0 && errno == EINTR) {
    }
}

#ifdef IOTC_REF_MEASURE
/* --- Measurement (IOTC_MEASURE, api-design.md, section 14, 5d) ------------------------ */

#include <mbedtls/memory_buffer_alloc.h>

#define STACK_PAINT (128U * 1024U)
#define PAINT_BYTE 0xA5U

static uintptr_t stack_low;   /* the painted area's lowest address */

/* Paint the stack below main()'s frame, so its deepest use shows later as the
 * first byte that isn't the paint. */
__attribute__((noinline)) static void stack_paint(void)
{
    volatile uint8_t area[STACK_PAINT];

    for (size_t i = 0; i < sizeof(area); i++) {
        area[i] = PAINT_BYTE;
    }
    stack_low = (uintptr_t)&area[0];
}

/* The stack used below main()'s frame since stack_paint(), at most STACK_PAINT. */
__attribute__((noinline)) static size_t stack_used(void)
{
    const volatile uint8_t *p = (const volatile uint8_t *)stack_low;
    size_t i = 0;

    while (i < STACK_PAINT && p[i] == PAINT_BYTE) {
        i++;
    }
    return STACK_PAINT - i;
}

static size_t stack_init;   /* iotc_init()'s: the token's library runs on this stack */

static void log_memory(void)
{
    size_t peak = 0;
    size_t blocks = 0;

    mbedtls_memory_buffer_alloc_max_get(&peak, &blocks);
    app_log("info", "memory",
            "\"pool_peak\":%zu,\"pool_blocks\":%zu,\"pool_size\":%u,\"stack_init\":%zu,\"stack\":%zu", peak,
            blocks, (unsigned int)IOTC_TLS_POOL, stack_init, stack_used());
}
#endif

/* s as the inside of a JSON string, without the quotes, cut to fit. */
#define ESCAPED_MAX 160U   /* escaped()'s longest result, with its terminator */

const char *escaped(const uint8_t *s, size_t len)
{
    static char out[ESCAPED_MAX];
    size_t n = 0;

    for (size_t i = 0; i < len && n + 7U < sizeof(out); i++) {
        if (s[i] == '"' || s[i] == '\\') {
            out[n++] = '\\';
            out[n++] = (char)s[i];
        } else if (s[i] < 0x20U || s[i] >= 0x7FU) {
            n += (size_t)snprintf(&out[n], sizeof(out) - n, "\\u%04x", s[i]);
        } else {
            out[n++] = (char)s[i];
        }
    }
    out[n] = '\0';
    return out;
}

/* --- Publishing ----------------------------------------------------------------------- */

static slot_t *free_slot(void)
{
    for (int i = 0; i < SLOTS; i++) {
        if (!slots[i].busy) {
            return &slots[i];
        }
    }
    return NULL;
}

/* Replies that the server hasn't acknowledged. */
static unsigned int replies_waiting(void)
{
    unsigned int n = 0;

    for (int i = 0; i < SLOTS; i++) {
        n += slots[i].busy && slots[i].reply ? 1U : 0U;
    }
    return n;
}

/* Publish payload on topic from a slot of its own. */
static iotc_status_t publish(const char *topic, const uint8_t *payload, size_t len, uint8_t q)
{
    slot_t *s = free_slot();
    iotc_msg_t m;
    iotc_status_t status;

    if (s == NULL || len > sizeof(s->payload)) {
        app_log("warn", "not_published", "\"topic\":\"%s\",\"why\":\"%s\"", topic,
                s == NULL ? "no free slot" : "too large");
        return s == NULL ? IOTC_E_FULL : IOTC_E_TOO_LARGE;
    }
    memcpy(s->payload, payload, len);
    memset(&m, 0, sizeof(m));   /* no properties, and whatever iotc_msg_t gains later */
    m.topic = topic;
    m.topic_len = (uint16_t)strlen(topic);
    m.payload = s->payload;
    m.payload_len = len;
    m.qos = q;
    m.retain = false;
    status = iotc_publish(&client, &m, &s->id);
    if (status != IOTC_OK) {
        app_log("warn", "not_published", "\"topic\":\"%s\",\"why\":\"%s\"", topic, iotc_status_name(status));
        return status;
    }
    s->busy = true;
    s->reply = topic == reply_topic;
    return IOTC_OK;
}

static ref_uptime_t uptime;
static ref_commands_t commands;      /* the last ones done, and their limits */
static ref_refused_t too_many_commands;
static ref_refused_t too_many_orders;

static uint32_t uptime_now(void)
{
    return ref_uptime_s(&uptime, pal_now_ms(&pal));
}

/* What is refused for its limit: a problem in the health report, until none
 * has been for an hour, and its count in the log. */
static void log_refused(uint32_t now_s)
{
    if (ref_refused_log(&too_many_commands, now_s)) {
        app_log("warn", "commands_refused", "\"since_start\":%u", too_many_commands.count);
    }
    if (ref_refused_log(&too_many_orders, now_s)) {
        app_log("warn", "orders_refused", "\"since_start\":%u", too_many_orders.count);
    }
}

/* Nothing else may wake the loop when a flood has ended: its count is still
 * to be logged. */
static uint32_t log_by(uint32_t now, uint32_t next)
{
    const bool more = too_many_commands.count != too_many_commands.logged ||
                      too_many_orders.count != too_many_orders.logged;

    return more && (int32_t)(now + 1000U - next) < 0 ? now + 1000U : next;
}

static void refused(ref_refused_t *what, const char *code)
{
    const uint32_t now_s = uptime_now();

    if (health != NULL) {
        (void)iotc_health_problem(health, code, true);
    }
    ref_refused_now(what, now_s);
    log_refused(now_s);
}

static void look_at_refused(uint32_t now_s)
{
    const bool commands_over = ref_refused_over(&too_many_commands, now_s);
    const bool orders_over = ref_refused_over(&too_many_orders, now_s);

    log_refused(now_s);
    if (commands_over && health != NULL) {
        (void)iotc_health_problem(health, "commands_refused", false);
    }
    if (orders_over && health != NULL) {
        (void)iotc_health_problem(health, "orders_refused", false);
    }
}

static void on_led(bool on)
{
    app_log("info", "led", "\"on\":%s", on ? "true" : "false");
}

/* A command, answered on the reply topic (ref_commands.h). */
static void on_command(void *ctx, const iotc_rx_msg_t *m)
{
    char reply[REF_REPLY_MAX];
    size_t len = 0;
    ref_cmd_t c;

    (void)ctx;
    commands.waiting = replies_waiting();
    c = ref_command(&commands, m->payload, m->payload_len, m->retain, uptime_now(), io, reply, sizeof(reply), &len);
    if (c == REF_CMD_TOO_OFTEN) {
        refused(&too_many_commands, "commands_refused");
    } else {
        app_log("info", "command", "\"topic\":\"%s\",\"bytes\":%zu,\"qos\":%u,\"dup\":%s,\"command\":\"%s\"",
                escaped(m->topic, m->topic_len), m->payload_len, m->qos, m->dup ? "true" : "false",
                ref_command_name(c));
    }
    if (len != 0U) {
        (void)publish(reply_topic, (const uint8_t *)reply, len, 1);
    }
}

/* A maintenance order (ref_maint.h). Only noted here: the client
 * acknowledges the message when this returns, and the main loop restarts.
 * Without registration nothing keeps old orders out (REG-15), so none is
 * taken. */
static void on_maintenance(void *ctx, const iotc_rx_msg_t *m)
{
    const char *order = "unregistered";

    (void)ctx;
    if (registering) {
        const ref_order_t o = ref_maint_order(&maint, m->payload, m->payload_len, m->retain, uptime_now());

        if (o == REF_ORDER_TOO_OFTEN) {
            refused(&too_many_orders, "orders_refused");
            return;
        }
        order = ref_order_name(o);
    }
    app_log("info", "maintenance", "\"topic\":\"%s\",\"bytes\":%zu,\"qos\":%u,\"order\":\"%s\"",
            escaped(m->topic, m->topic_len), m->payload_len, m->qos, order);
}

static uint32_t random_number(void)
{
    uint32_t r = 0;

    (void)pal_random(&pal, (uint8_t *)&r, sizeof(r));
    return r;
}

/* The cloud answered this device, whatever it said. */
static void heard(void)
{
    if (check.every_s != 0U) {
        ref_check_heard(&check, ref_uptime_s(&uptime, pal_now_ms(&pal)), random_number());
        ref_heard_now();
        memset(&monitored, 0, sizeof(monitored));
    }
}

static void on_check_ack(void *ctx, const iotc_rx_msg_t *m)
{
    const bool ok = ref_check_answer(&check, m->payload, m->payload_len, m->retain);

    (void)ctx;
    if (ok) {
        heard();   /* first, so that who reads the log finds it noted */
    }
    app_log("info", ok ? "check_answered" : "check_ignored", "");
}

static void on_event(void *ctx, const iotc_event_t *e)
{
    (void)ctx;
    switch (e->type) {
    case IOTC_EV_CONNECTED: {
        /* Subscribing is only for a connection. A subscription the client
         * already holds, from an earlier one, it makes again itself on a new
         * session (MQTT-6): then the call says IOTC_E_STATE. */
        iotc_sub_t *const subs[3] = { &cmd_sub, &maint_sub, &check_sub };

        for (size_t i = 0; i < (check.every_s != 0U ? 3U : 2U); i++) {
            iotc_status_t status = iotc_subscribe(&client, subs[i]);

            if (status != IOTC_OK && status != IOTC_E_STATE) {
                app_log("warn", "not_subscribed", "\"filter\":\"%s\",\"why\":\"%s\"", subs[i]->filter,
                        iotc_status_name(status));
            }
        }
        break;
    }
    case IOTC_EV_PUBLISHED:
        if (e->u.published.result == IOTC_PUB_ACKNOWLEDGED) {
            ref_tty_radio_on();
        }
        for (int i = 0; i < SLOTS; i++) {
            if (slots[i].busy && slots[i].id == e->u.published.id) {
                slots[i].busy = false;   /* the buffer is ours again */
            }
        }
        app_log(e->u.published.result <= IOTC_PUB_ACKNOWLEDGED ? "info" : "warn", "published",
                "\"id\":%u,\"result\":%d,\"why\":%u,\"reason_code\":%u", e->u.published.id, (int)e->u.published.result,
                e->u.published.why, e->u.published.server.code);
        break;
    case IOTC_EV_DISCONNECTED:
        reg_answered = false;
        if (e->u.disconnected.reason == IOTC_REASON_TLS_REFUSED ||
            ((e->u.disconnected.reason == IOTC_REASON_CONNACK_REFUSED ||
              e->u.disconnected.reason == IOTC_REASON_SERVER_DISCONNECT) &&
             ref_check_refusal(e->u.disconnected.server.code))) {
            heard();   /* it has decided: a restart changes nothing */
        }
        break;
    case IOTC_EV_SUBSCRIBED:
        if (e->u.subscription.sub == &maint_sub) {
            maint_subscribed = e->u.subscription.ok;
        }
        app_log(e->u.subscription.ok ? "info" : "warn", "subscribed",
                "\"filter\":\"%s\",\"ok\":%s,\"granted_qos\":%u,\"why\":%u,\"reason_code\":%u",
                e->u.subscription.sub->filter,
                e->u.subscription.ok ? "true" : "false", e->u.subscription.granted_qos, e->u.subscription.why,
                e->u.subscription.server.code);
        break;
    default:
        break;   /* the client's own log events say the rest */
    }
}

/* --- Registration and its domain (--register) --------------------------------------- */

static iotc_status_t write_app_section(iotc_json_writer_t *w, void *ctx)
{
    (void)ctx;
    iotc_json_str(w, "version", APP_VERSION);
    if (maint.last[0] != '\0') {
        iotc_json_str(w, "last_order", maint.last);   /* carried out */
    }
    registered = update.rec;
    if (update.rec.state != UPD_NONE) {
        iotc_json_obj(w, "update");
        iotc_json_str(w, "id", update.rec.id);
        iotc_json_str(w, "version", update.rec.version);
        iotc_json_str(w, "result", upd_state_name(update.rec.state));
        if (update.rec.old_changed) {
            iotc_json_bool(w, "old_changed", true);
        }
        iotc_json_end(w);
    }
    if (monitored.restarts != 0U) {
        iotc_json_obj(w, "monitor");
        iotc_json_u32(w, "restarts", monitored.restarts);
        iotc_json_u32(w, "silent_s", monitored.silent_s);
        iotc_json_end(w);
    }
    return IOTC_OK;
}

/* The last registration has the update's result already: it changed before that was written. */
static bool result_registered(void)
{
    return registered.state == update.rec.state && strcmp(registered.id, update.rec.id) == 0;
}

static void on_reg_event(void *ctx, const iotc_reg_event_t *e)
{
    (void)ctx;
    if (e->type != IOTC_REG_EV_UNREGISTERED) {
        heard();
    }
    switch (e->type) {
    case IOTC_REG_EV_REGISTERED:
        gate_open = true;
        reg_answered = true;
        app_log("info", "registered", "");
        break;
    case IOTC_REG_EV_REFUSED:
        gate_open = false;
        ref_io_safe(io);
        app_log("warn", "registration_refused", "\"reason\":\"%s\"",
                escaped((const uint8_t *)e->reason, strlen(e->reason)));
        break;
    case IOTC_REG_EV_UNREGISTERED:
        gate_open = false;
        app_log("info", "unregistered", "");
        break;
    case IOTC_REG_EV_HELD:   /* a product stops its work here: the reference has its LED */
        gate_open = false;
        reg_answered = true;
        ref_io_safe(io);
        app_log("warn", "registration_held", "\"reason\":\"%s\"",
                e->reason != NULL ? escaped((const uint8_t *)e->reason, strlen(e->reason)) : "");
        break;
    }
}

static uint32_t ms_now(void *ctx)
{
    return pal_now_ms(ctx);
}

/* The signed update's part of the main loop: hand on an order, see what
 * became of it, and say that a system on trial works. */
static void look_at_update(uint32_t now, uint32_t *next)
{
    if (maint.update && update.order[0] == '\0') {
        ref_update_install(&update, maint.update_id, maint.version);
    }
    switch (ref_update_poll(&update, now, next)) {
    case REF_UPD_TAKEN:
        app_log("info", "updating", "\"order\":\"%s\",\"version\":\"%s\",\"kept\":%s", maint.update_id, maint.version,
                ref_maint_taken(&maint, client.pal, uptime_now()) == IOTC_OK ? "true" : "false");
        break;
    case REF_UPD_NOT_TAKEN:
        app_log("warn", "update_not_taken", "\"order\":\"%s\"", maint.update_id);
        maint.update = false;
        break;
    case REF_UPD_CHANGED:
        app_log("info", "update", "\"order\":\"%s\",\"version\":\"%s\",\"result\":\"%s\"", update.rec.id,
                update.rec.version, upd_state_name(update.rec.state));
        if (update.rec.state == UPD_RESTART) {
            ref_maint_restart(&maint, update.rec.id);
        } else if (update.rec.state != UPD_INSTALLING) {
            register_again = true;
        }
        break;
    case REF_UPD_NOTHING:
        break;
    }
    if (update.rec.state == UPD_TRIAL && maint_subscribed && reg_answered) {
        ref_update_works(&update);
    }
}

/* The system monitor's part of the main loop: ask, or connect again. true:
 * connect again. */
static bool look_at_check(uint32_t now, uint32_t *next)
{
    const bool connected = iotc_state(&client) == IOTC_CONNECTED;
    const uint32_t now_s = ref_uptime_s(&uptime, now);
    char question[REF_CHECK_MAX];
    size_t len;

    switch (ref_check_look(&check, now_s, connected, gate_open, random_number())) {
    case REF_CHECK_ASK:
        len = ref_check_message(&check, question, sizeof(question));
        app_log("info", "check", "");
        (void)publish(check_topic, (const uint8_t *)question, len, 1);
        break;
    case REF_CHECK_RECONNECT:
        app_log("warn", "check_reconnect", "\"silent_s\":%u", now_s - check.heard_s);
        return true;
    case REF_CHECK_NOTHING:
        break;
    }
    if (check.every_s != 0U && connected) {
        const uint32_t at = gate_open && check.ask_s < check.reconnect_s ? check.ask_s : check.reconnect_s;
        uint32_t wait_s = at > now_s ? at - now_s : 0U;

        wait_s = wait_s < 3600U ? wait_s : 3600U;
        if ((int32_t)(now + wait_s * 1000U - *next) < 0) {
            *next = now + wait_s * 1000U;
        }
    }
    return false;
}

/* A telemetry message was due: the health report's work and problem. Done is
 * what the client took; until the cloud lets the device in, or while it is
 * held, no work is expected of it, or it would look like one that doesn't work. */
static void tell_health(iotc_status_t sent, bool failed)
{
    if (health != NULL) {
        if (sent != IOTC_E_GATED) {
            iotc_health_work(health, 1, sent == IOTC_OK && !failed ? 1U : 0U);
        }
        (void)iotc_health_problem(health, "sensor_read", failed);
    }
}

/* After iotc_init(), before the configuration model, which takes its domain. */
static iotc_status_t start_health(const char *modem_port)
{
    iotc_health_config_t hc;
    iotc_status_t status;

    memset(&hc, 0, sizeof(hc));   /* hourly, and no sections of its own */
    health = &health_module;
    status = iotc_health_init(health, &client, &hc);
    if (status == IOTC_OK && modem_port != NULL) {
        status = iotc_health_modem_init(&modem, health);
        if (status == IOTC_OK && !ref_tty_start(modem_port, &modem)) {
            status = IOTC_E_INTERNAL;
        }
    }
    return status;
}

/* After the configuration model, whose config section it writes. */
static iotc_status_t start_registration(void)
{
    static const iotc_reg_section_t sections[] = { { "app", write_app_section, NULL } };
    iotc_reg_config_t rc;

    memset(&rc, 0, sizeof(rc));
    rc.sections = sections;
    rc.n_sections = 1;
    rc.model = ref_model_hook();
    rc.on_event = on_reg_event;
    rc.ack_timeout_ms = reg_ack_timeout_ms;
    return iotc_reg_init(&reg, &client, &rc);
}

/* --- Forwarding ---------------------------------------------------------------------------- */

#ifdef IOTC_REF_FWD
static int config_error(const char *message);

static iotc_status_t count_item(void *ctx, size_t index, const iotc_json_t *value, iotc_json_type_t type)
{
    (void)index;
    (void)value;
    (void)type;
    (*(size_t *)ctx)++;
    return IOTC_OK;
}

/* The local file, with the options. With the registration module, the rules
 * are the cloud's to give (CFG-10, FWD-31): rules in the file are refused,
 * not quietly ignored. 0, or 1 when the file can't be used, 2 for rules. */
static int load_forwarder(void)
{
    iotc_fwd_why_t why = IOTC_FWD_WHY_INVALID;
    iotc_json_t arr;
    size_t n = 0;
    iotc_status_t s = iotc_fwd_linux_load(forwarder, fwd_file, sizeof(fwd_file), &fwd_cfg, &fwd_rules, &why);

    if (s != IOTC_OK) {
        app_log("error", "forwarder_file", "\"status\":\"%s\"", iotc_status_name(s));
        return 1;
    }
    if (registering && iotc_json_get_arr(&fwd_rules, "rules", &arr) == IOTC_OK) {
        (void)iotc_json_items(&arr, count_item, &n);
    }
    if (n != 0U) {
        return config_error("--forwarder: with --register, the cloud gives the rules: leave fwd out of the file");
    }
    return 0;
}

/* After iotc_init(), before the configuration model, which takes its
 * domain. With registration, the forwarder starts with no rules, and
 * forwards nothing until the cloud's fwd domain arrives or a kept one is
 * applied (FWD-31). */
static iotc_status_t start_forwarder(void)
{
    iotc_fwd_why_t why = IOTC_FWD_WHY_INVALID;
    const char *rule = NULL;
    size_t need;
    iotc_status_t s;

    need = iotc_fwd_memory(&fwd_cfg);
    fwd_memory = malloc(need != 0U ? need : 1U);   /* the library never allocates (decision 2) */
    if (fwd_memory == NULL) {
        return IOTC_E_TOO_LARGE;
    }
    s = iotc_fwd_init(&fwd, &client, &fwd_cfg, fwd_memory, need);   /* says why in fwd.failed */
    if (s == IOTC_OK && !registering) {
        s = iotc_fwd_set_rules(&fwd, &fwd_rules, &why, &rule);      /* says why in fwd.rules */
    }
    if (s == IOTC_OK) {
        s = iotc_fwd_linux_transport(&fwd_sock, &pal, &fwd.cfg, &fwd_transport);
    }
    if (s == IOTC_OK) {
        s = iotc_fwd_start(&fwd, &fwd_transport);
    }
    if (s == IOTC_OK) {
        app_log("info", "forwarder", "\"memory\":%zu", need);
    }
    return s;
}

static uint32_t total(const iotc_fwd_counts_t *c)
{
    uint32_t n = 0;

    for (size_t i = 0; i < IOTC_FWD_DROPS; i++) {
        n += c->dropped[i];
    }
    return n;
}

#define FWD_STATS \
    "\"up_forwarded\":%u,\"up_dropped\":%u,\"up_no_rule\":%u,\"up_qos0_stall\":%u," \
    "\"up_expired\":%u,\"up_props_dropped\":%u," \
    "\"down_forwarded\":%u,\"down_dropped\":%u,\"down_buffer_full\":%u," \
    "\"down_expired\":%u,\"down_props_dropped\":%u," \
    "\"local_state\":\"%s\",\"local_connects\":%u,\"local_sessions_lost\":%u,\"stalls\":%u," \
    "\"window_full_ms\":%u,\"window_peak\":%u,\"down_buffer_peak\":%u,\"latency_max_ms\":%u," \
    "\"over_server\":%u,\"no_retain\":%u,\"rule_set\":\"%s\""

/* app.fwd_stats at its longest fits app_log()'s body: the format, 20
 * counters of 10 digits, the local state's name (under 32) and the rule
 * set, escaped. C99 has no static assertion: a negative array size stops
 * the build. */
typedef char fwd_stats_fits[sizeof(FWD_STATS) + 20U * 10U + 32U + ESCAPED_MAX <= APP_LOG_BODY ? 1 : -1];

static void log_forwarder(void)
{
    iotc_fwd_stats_t st;
    uint32_t stalls = 0;

    iotc_fwd_stats(&fwd, &st);
    for (size_t i = 0; i < IOTC_FWD_STALLS; i++) {
        stalls += st.stalls[i];
    }
    app_log("info", "fwd_stats", FWD_STATS,
            st.up.forwarded, total(&st.up), st.up.dropped[IOTC_FWD_DROP_NO_RULE],
            st.up.dropped[IOTC_FWD_DROP_QOS0_STALL], st.up.dropped[IOTC_FWD_DROP_EXPIRED], st.up_props_dropped,
            st.down.forwarded, total(&st.down), st.down.dropped[IOTC_FWD_DROP_BUFFER_FULL],
            st.down.dropped[IOTC_FWD_DROP_EXPIRED], st.down_props_dropped,
            iotc_log_value_name(IOTC_KEY_LOCAL_STATE, (uint32_t)st.local_state), st.local_connects,
            st.local_sessions_lost, stalls, st.window_full_ms, st.window_peak, st.down_buffer_peak,
            st.latency_max_ms, st.over_server, st.no_retain, escaped((const uint8_t *)st.version, strlen(st.version)));
}
#endif

/* --- Configuration --------------------------------------------------------------------- */

static void on_signal(int sig)
{
    (void)sig;
    stop_asked = 1;
    pal_wake(&pal);   /* async-signal-safe: an eventfd write */
}

static bool read_file(const char *path, uint8_t **buf, size_t *len)
{
    FILE *f = fopen(path, "rb");
    long size;

    *buf = NULL;
    if (f == NULL) {
        return false;
    }
    if (fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0) {
        *buf = malloc((size_t)size + 1U);
        if (*buf != NULL && fread(*buf, 1, (size_t)size, f) == (size_t)size) {
            (*buf)[size] = 0;
            *len = (size_t)size;
        } else {
            free(*buf);
            *buf = NULL;
        }
    }
    (void)fclose(f);
    return *buf != NULL;
}

static int config_error(const char *message)
{
    app_log("error", "config_error", "\"message\":\"%s\"", message);
    return 2;
}

/* A press of the button, if one is due, on the event topic. */
static void look_at_button(uint32_t now)
{
    if (ref_button_look(&button, io, every != 0U, gate_open && iotc_state(&client) == IOTC_CONNECTED, now)) {
        char body[REF_EVENT_MAX] = "";
        size_t len = ref_button_event(button.n, body, sizeof(body));

        if (len != 0U) {
            (void)publish(event_topic, (const uint8_t *)body, len, 1);
        }
    }
}

static uint32_t number(const char *s)
{
    return (uint32_t)strtoul(s, NULL, 10);
}

/* --publish-limit MESSAGES[,BYTES], a second: 0 is none. */
static void publish_limit(const char *s, iotc_publish_limit_t *limit)
{
    const char *bytes = strchr(s, ',');

    limit->messages_per_s = number(s) != 0U ? number(s) : IOTC_NO_LIMIT;
    if (bytes != NULL) {
        limit->bytes_per_s = number(bytes + 1) != 0U ? number(bytes + 1) : IOTC_NO_LIMIT;
    }
}

/* A secret's file: its first line, without its line ending. */
static bool read_secret(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "r");
    size_t n;

    if (f == NULL) {
        return false;
    }
    n = fread(buf, 1, cap - 1U, f);
    (void)fclose(f);
    buf[n] = '\0';
    n = strcspn(buf, "\r\n");
    buf[n] = '\0';
    return true;
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        { "host", required_argument, NULL, 'h' }, { "port", required_argument, NULL, 'p' },
        { "ca", required_argument, NULL, 'a' }, { "module", required_argument, NULL, 'm' },
        { "token", required_argument, NULL, 't' }, { "key", required_argument, NULL, 'k' },
        { "pin-file", required_argument, NULL, 'f' }, { "client-id", required_argument, NULL, 'i' },
        { "profile", required_argument, NULL, 'P' }, { "keep-alive", required_argument, NULL, 'K' },
        { "clean", no_argument, NULL, 'c' }, { "session-expiry", required_argument, NULL, 'x' },
        { "publish-every", required_argument, NULL, 'e' }, { "qos", required_argument, NULL, 'q' },
        { "backoff-base", required_argument, NULL, 'b' }, { "backoff-max", required_argument, NULL, 'B' },
        { "backoff-refused", required_argument, NULL, 'R' }, { "backoff-refused-max", required_argument, NULL, 'N' },
        { "fallback-span-ms", required_argument, NULL, 'L' }, { "dns-server", required_argument, NULL, 'd' },
        { "dns-timeout", required_argument, NULL, 'o' }, { "dns-tries", required_argument, NULL, 'T' },
        { "model", required_argument, NULL, 'M' }, { "register", no_argument, NULL, 'r' },
        { "reg-ack-timeout", required_argument, NULL, 'A' }, { "telemetry-serial", required_argument, NULL, 'S' },
        { "command-serial", required_argument, NULL, 'C' }, { "forwarder", required_argument, NULL, 'F' },
        { "will", required_argument, NULL, 'W' }, { "proxy", required_argument, NULL, 'X' },
        { "proxy-auth-file", required_argument, NULL, 'U' }, { "state-dir", required_argument, NULL, 'D' },
        { "io", required_argument, NULL, 'I' }, { "io-fail-every", required_argument, NULL, 'E' },
        { "storage-retry-ms", required_argument, NULL, 'G' },
        { "update-socket", required_argument, NULL, 'Y' }, { "monitor-check", required_argument, NULL, 'J' },
        { "monitor-record", required_argument, NULL, 'O' }, { "health", no_argument, NULL, 'H' },
        { "modem", required_argument, NULL, 'Q' }, { "publish-limit", required_argument, NULL, 'V' },
        { "server-name", required_argument, NULL, 'n' }, { "site-dir", required_argument, NULL, 'Z' },
        { "orders-every", required_argument, NULL, 'j' }, { "change-every-ms", required_argument, NULL, 'g' },
        { NULL, 0, NULL, 0 },
    };
    static iotc_blob_t anchors[MAX_ANCHORS];
    static const char *names[MAX_NAMES];
    static iotc_will_t will = { NULL, (const uint8_t *)"offline", 7, 1, false };
    iotc_pal_linux_config_t pc;
    iotc_config_t cfg;
    struct sigaction sa;
    const char *pin_file = NULL;
    char pin[128] = "";
    const char *proxy_auth_file = NULL;
    char proxy_auth[256] = "";
    uint32_t next = 0, stop_by = 0;
    ref_timer_t telemetry = { 0, 0 };
    uint32_t feed_every = 0, next_feed = 0;   /* systemd's watchdog; 0: none */
    bool stopping = false;
    bool restarting = false;
    bool reconnecting = false;
    bool every_given = false;
    const char *telemetry_serial = NULL;
    const char *command_serial = NULL;
    const char *update_socket = NULL;
    const char *monitor_record = NULL;
    uint32_t check_every_s = 0;
    uint32_t orders_every_s = 0;            /* 0: ref_maint.h's */
    bool asks = false;
    bool reports_health = false;
    const char *modem_port = NULL;
    const char *io_kind = NULL;
    uint32_t io_fail_every = 0;
    iotc_status_t status;
    int opt;

    memset(&pc, 0, sizeof(pc));
    memset(&cfg, 0, sizeof(cfg));
    cfg.keep_alive_s = 300;  /* 0 turns keep-alive off (docs/health-report.md, section 7) */
    cfg.trust.anchors = anchors;
    cfg.trust.names = names;
    cfg.on_event = on_event;
    while ((opt = getopt_long(argc, argv, "", options, NULL)) != -1) {
        switch (opt) {
        case 'h': cfg.host = optarg; break;
        case 'p': cfg.port = (uint16_t)number(optarg); break;
        case 'V': publish_limit(optarg, &cfg.limit); break;
        case 'a': {
            uint8_t *der;
            size_t len = 0;

            if (cfg.trust.n_anchors == MAX_ANCHORS || !read_file(optarg, &der, &len)) {
                return config_error("can't read a --ca file, or too many");
            }
            anchors[cfg.trust.n_anchors].data = der;
            anchors[cfg.trust.n_anchors++].len = len;
            break;
        }
        case 'n':
            if (cfg.trust.n_names == MAX_NAMES) {
                return config_error("--server-name: too many");
            }
            names[cfg.trust.n_names++] = optarg;
            break;
        case 'm': cfg.identity.module_path = optarg; break;
        case 't': cfg.identity.token_label = optarg; break;
        case 'k': cfg.identity.key_label = optarg; break;
        case 'f': pin_file = optarg; break;
        case 'i': cfg.client_id = optarg; break;
        case 'P':
            if (strcmp(optarg, "aws") != 0 && strcmp(optarg, "generic") != 0) {
                return config_error("--profile: generic or aws");
            }
            cfg.profile = strcmp(optarg, "aws") == 0 ? iotc_profile_aws_iot() : iotc_profile_generic();
            break;
        case 'K': cfg.keep_alive_s = (uint16_t)number(optarg); break;
        case 'c': cfg.clean_session = true; break;
        case 'x': cfg.session_expiry_s = number(optarg); break;
        case 'e': every = number(optarg); every_given = true; break;
        case 'q': qos = (uint8_t)number(optarg); break;
        case 'b': cfg.backoff.base_ms = number(optarg); break;
        case 'B': cfg.backoff.max_ms = number(optarg); break;
        case 'R': cfg.backoff.refused_ms = number(optarg); break;
        case 'N': cfg.backoff.refused_max_ms = number(optarg); break;
        case 'L': fallback_span_ms = number(optarg); break;
        case 'G': storage_retry_ms = number(optarg); break;
        case 'd': pc.dns_servers = optarg; break;
        case 'o': pc.dns_timeout_ms = number(optarg); break;
        case 'T': pc.dns_tries = number(optarg); break;
        case 'M': pc.model = optarg; break;
        case 'r': registering = true; break;
        case 'A': reg_ack_timeout_ms = number(optarg); break;
        case 'S': telemetry_serial = optarg; break;
        case 'C': command_serial = optarg; break;
        case 'F': forwarder = optarg; break;
        case 'Z': site_dir = optarg; break;
        case 'X': pc.proxy = optarg; break;
        case 'U': proxy_auth_file = optarg; break;
        case 'D': pc.state_dir = optarg; break;
        case 'I': io_kind = optarg; break;
        case 'Y': update_socket = optarg; break;
        case 'J': check_every_s = number(optarg); asks = true; break;
        case 'j': orders_every_s = number(optarg); break;
        case 'g': change_every_ms = number(optarg); break;
        case 'O': monitor_record = optarg; break;
        case 'H': reports_health = true; break;
        case 'Q': modem_port = optarg; break;
        case 'E': io_fail_every = number(optarg); break;
        case 'W':
            will.topic = optarg;
            cfg.will = &will;
            break;
        default: return config_error("unknown option: see app/iotc_ref.c");
        }
    }
    if (cfg.host == NULL || cfg.port == 0U || cfg.trust.n_anchors == 0U || cfg.identity.module_path == NULL ||
        cfg.identity.key_label == NULL || qos > 1U) {
        return config_error("--host, --port, --ca, --module and --key are needed; --qos is 0 or 1");
    }
    if ((io_kind != NULL && strcmp(io_kind, "sim") != 0) || (io_kind == NULL && io_fail_every != 0U)) {
        return config_error("--io: sim; --io-fail-every is for it");
    }
    if (asks && (check_every_s == 0U || !registering)) {
        return config_error("--monitor-check: seconds, with --register");
    }
    if (modem_port != NULL && !reports_health) {
        return config_error("--modem: with --health");
    }
    if (io_kind != NULL) {
        ref_io_sim(&sim_table, &sim, io_fail_every, on_led);
        io = &sim_table;
    }
    gate_open = !registering;
    if (registering && every_given) {
        /* Telemetry is a capability: the cloud's telemetry domain enables it (CFG-10) */
        return config_error("--publish-every: not with --register, where the cloud's telemetry domain sets it");
    }
    if (registering && ref_model_options(pc.state_dir != NULL, forwarder != NULL) != NULL) {
        return config_error(ref_model_options(pc.state_dir != NULL, forwarder != NULL));
    }
    if (site_dir != NULL && (!registering || forwarder == NULL)) {
        return config_error("--site-dir: with --register and --forwarder");
    }
#ifndef IOTC_REF_FWD
    if (forwarder != NULL) {
        return config_error("--forwarder needs a build with IOTC_FWD: the fwd preset");
    }
#else
    if (forwarder != NULL) {
        int e = load_forwarder();

        if (e != 0) {
            return e;
        }
    }
#endif
    if (pin_file != NULL) {
        if (!read_secret(pin_file, pin, sizeof(pin))) {
            return config_error("can't read the --pin-file");
        }
        cfg.identity.pin = pin;
    }
    if (proxy_auth_file != NULL) {
        if (!read_secret(proxy_auth_file, proxy_auth, sizeof(proxy_auth))) {
            return config_error("can't read the --proxy-auth-file");
        }
        pc.proxy_auth = proxy_auth;
    }

#ifdef IOTC_REF_MEASURE
    stack_paint();   /* before iotc_init(): opening the identity counts too */
#endif
    if (iotc_pal_linux_init(&pal, &pc) != IOTC_OK) {
        return 1;
    }
    if (registering && ref_maint_start(&maint, &pal)) {
        iotc_pal_linux_set_boot_reason(&pal, "reset");   /* ordered; otherwise the program can't tell */
    }
    if (registering && orders_every_s != 0U) {
        ref_maint_every(&maint, orders_every_s);
    }
    if (ref_heard_open(asks, monitor_record, &monitored)) {
        iotc_pal_linux_set_boot_reason(&pal, "reset");
    }
    ref_update_open(&update, registering ? update_socket : NULL, ms_now, &pal);
    maint.updates = update.path != NULL;
    feed_every = ref_notify_open();
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;   /* no SA_RESTART: the wait returns at once */
    (void)sigaction(SIGTERM, &sa, NULL);
    (void)sigaction(SIGINT, &sa, NULL);

    status = iotc_init(&client, &cfg, &pal);   /* opens and checks the identity (ID-12) */
    memset(pin, 0, sizeof(pin));               /* the token has it now */
#ifdef IOTC_REF_MEASURE
    stack_init = stack_used();
    stack_paint();   /* again: from here, the loop's own */
#endif
#ifdef IOTC_REF_FWD
    if (status == IOTC_OK && forwarder != NULL) {
        status = start_forwarder();
    }
#endif
    if (status == IOTC_OK && reports_health) {
        status = start_health(modem_port);
    }
    if (status == IOTC_OK && registering) {
        const void *fwd_domain = NULL;

#ifdef IOTC_REF_FWD
        fwd_domain = forwarder != NULL ? iotc_fwd_recon_domain(&fwd) : NULL;
#endif
        status = ref_model_start(fwd_domain);   /* applies what storage has, before the first step */
    }
    if (status == IOTC_OK && registering) {
        status = start_registration();   /* after iotc_init(), before the first step */
    }
    if (status != IOTC_OK) {
        app_log("error", "init_failed", "\"status\":\"%s\"", iotc_status_name(status));
        return 1;
    }
    (void)snprintf(telemetry_topic, sizeof(telemetry_topic), "d2c/%s/telemetry",
                   telemetry_serial != NULL ? telemetry_serial : iotc_serial(&client));
    (void)snprintf(event_topic, sizeof(event_topic), "d2c/%s/event", iotc_serial(&client));
    (void)snprintf(reply_topic, sizeof(reply_topic), "d2c/%s/reply", iotc_serial(&client));
    (void)snprintf(cmd_topic, sizeof(cmd_topic), "c2d/%s/cmd",
                   command_serial != NULL ? command_serial : iotc_serial(&client));
    cmd_sub.filter = cmd_topic;
    cmd_sub.qos = 1;
    cmd_sub.on_message = on_command;
    (void)snprintf(maint_topic, sizeof(maint_topic), "c2d/%s/maint", iotc_serial(&client));
    maint_sub.filter = maint_topic;
    maint_sub.qos = 1;
    maint_sub.on_message = on_maintenance;
    maint_sub.while_held = true;
    (void)snprintf(check_topic, sizeof(check_topic), "d2c/%s/check", iotc_serial(&client));
    (void)snprintf(check_ack_topic, sizeof(check_ack_topic), "c2d/%s/check/ack", iotc_serial(&client));
    check_sub.filter = check_ack_topic;
    check_sub.qos = 1;
    check_sub.on_message = on_check_ack;
    app_log("info", "started", "\"serial\":\"%s\",\"client_size\":%zu,\"model\":\"%s\"", iotc_serial(&client),
            sizeof(client), ref_model_name);
    ref_notify_ready();
    (void)iotc_connect(&client);   /* subscribes once connected: on_event() */
    telemetry.at = pal_now_ms(&pal);   /* the clock may be past 2^31 ms: never compare with 0 */
    next_feed = telemetry.at;
    ref_uptime_start(&uptime, telemetry.at);
    ref_commands_start(&commands, 0U);
    ref_check_start(&check, check_every_s, 0U);

    for (;;) {
        uint32_t now = pal_now_ms(&pal);

        look_at_refused(ref_uptime_s(&uptime, now));   /* at least every 49 days, for its clock's wrap */

        if (maint.asked && !stopping) {
            bool kept;

            if (ref_maint_done(&maint, &pal, true, uptime_now(), &kept)) {   /* before the restart: never twice */
                app_log(kept ? "info" : "warn", "restarting", "\"order\":\"%s\",\"kept\":%s", maint.next,
                        kept ? "true" : "false");
                restarting = true;   /* kept or not: full storage may be what the restart is for */
                stop_asked = 1;      /* which switches the LED off */
            } else {
                refused(&too_many_orders, "orders_refused");
                app_log("warn", "order_not_kept", "\"order\":\"%s\"", maint.next);
            }
        }
        if (register_again && !stopping && iotc_state(&client) != IOTC_IDLE && reg_answered) {
            register_again = false;
            if (!result_registered()) {
                reconnecting = true;
                (void)iotc_disconnect(&client);
            }
        }
        if (reconnecting && !stopping && iotc_state(&client) == IOTC_IDLE) {
            reconnecting = false;
            (void)iotc_connect(&client);
        }
        if (stop_asked != 0 && !stopping) {
            stopping = true;
            stop_by = now + STOP_MS;
            ref_io_safe(io);   /* whoever stops it: soon nothing is in control */
            (void)iotc_disconnect(&client);
        }
        if (stopping && (iotc_state(&client) == IOTC_IDLE || (int32_t)(now - stop_by) >= 0)) {
            break;
        }
        if (ref_due(&telemetry, now, every, !stopping && every != 0U && iotc_state(&client) == IOTC_CONNECTED)) {
            char body[REF_TELEMETRY_MAX] = "";
            bool failed;
            size_t len = ref_telemetry(io, seq++, body, sizeof(body), &failed);
            iotc_status_t sent = IOTC_E_TOO_LARGE;

            if (len != 0U) {
                sent = publish(telemetry_topic, (const uint8_t *)body, len, qos);
            }
            tell_health(sent, failed);
        }
        if (!stopping) {
            look_at_button(now);
        }
        (void)iotc_step(&client, now, &next);
        if (feed_every != 0U) {
            if ((int32_t)(now - next_feed) >= 0) {
                ref_notify_feed();   /* after a step, never from a timer (EVT-8) */
                next_feed = now + feed_every;
            }
            if ((int32_t)(next_feed - next) < 0) {
                next = next_feed;
            }
        }
        ref_every(&telemetry, every);   /* the step may have changed it */
        if (!stopping && every != 0U && iotc_state(&client) == IOTC_CONNECTED && (int32_t)(telemetry.at - next) < 0) {
            next = telemetry.at;
        }
        if (!stopping && io != NULL && every != 0U && (int32_t)(now + REF_BUTTON_POLL_MS - next) < 0) {
            next = now + REF_BUTTON_POLL_MS;   /* the button */
        }
        if (!stopping) {
            look_at_update(now, &next);
            if (look_at_check(now, &next)) {
                reconnecting = true;
                (void)iotc_disconnect(&client);
                next = now;
            }
        }
        if ((maint.asked || register_again || (reconnecting && iotc_state(&client) == IOTC_IDLE)) && !stopping) {
            next = now;   /* the step brought an order: at once */
        }
        pal_wait(&pal, log_by(now, next), iotc_wait_for(&client));
    }
    {
        iotc_stats_t st;

        iotc_stats(&client, &st);
        app_log("info", "stopped", "\"state\":%d,\"connects\":%u,\"published\":%u,\"received\":%u,"
                "\"longest_step_us\":%u", (int)iotc_state(&client), st.connects, st.published, st.received,
                st.longest_step_us);
    }
#ifdef IOTC_REF_MEASURE
    log_memory();
#endif
#ifdef IOTC_REF_FWD
    if (forwarder != NULL) {
        log_forwarder();
        free(fwd_memory);
    }
#endif
    ref_tty_stop();
    iotc_pal_linux_free(&pal);
    for (size_t i = 0; i < cfg.trust.n_anchors; i++) {
        free((void *)(uintptr_t)anchors[i].data);
    }
    return restarting ? EXIT_RESTART : 0;
}
