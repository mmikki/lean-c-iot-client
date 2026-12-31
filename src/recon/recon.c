/*
 * Configuration reconciliation in the client (docs/config-reconciliation.md):
 * the device's side (recon_device.c) on the module interface, the PAL's
 * storage and the client's crypto. It runs in the client's loop, on the
 * public API and the module interface only, as the registration does.
 *
 * A message from the cloud arrives inside the client's read, where nothing
 * can be sent: the device only marks what it owes, and the module's step,
 * which follows the read in the same iotc_step(), sends it.
 */
#include <stdio.h>
#include <string.h>

#include "iotc/iotc_recon.h"
#include "iotc_pal.h"
#include "recon_cbor.h"
#include "recon_own.h"
#include "recon_psa.h"

/* After a full send buffer, or a full command queue. */
#define RECON_RETRY_MS 100U
/* No deadline of its own: the loop's is an hour on, at most. */
#define RECON_IDLE_MS 3600000U
/* A message from the cloud besides a content: a change's other members,
 * a fetch, an acknowledgement. */
#define RECON_IN_OVERHEAD 128U
/* Changes dropped are logged this often. */
#define RECON_SAY_MS 60000U
#define RECON_ANSWER_EVERY_MS (RECON_ANSWER_EVERY_S * 1000U)

static const char *const out_types[] = {
    [RECON_STATE] = "state", [RECON_AUDIT] = "audit", [RECON_CONTENT] = "content",
};

static iotc_recon_t *recon_of(iotc_module_t *m)
{
    return (iotc_recon_t *)m;   /* m is the first member */
}

/* --- Log events (docs/log-events.md, module recon) ------------------------------------- */

static void set_state(iotc_recon_t *r, iotc_recon_state_t state)
{
    if (r->state == state) {
        return;
    }
    r->state = state;
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[1] = {
            IOTC_F_NAME(IOTC_KEY_RECON_STATE, (uint32_t)state),
        };

        iotc_log(r->c, IOTC_LOG_INFO, IOTC_LOG_RECON_STATE, f, 1);
    }
}

static void log_why(iotc_recon_t *r, iotc_log_level_t level, iotc_log_id_t id, iotc_recon_why_t why)
{
    const iotc_log_field_t f[1] = {
        IOTC_F_NAME(IOTC_KEY_RECON_WHY, (uint32_t)why),
    };

    iotc_log(r->c, level, id, f, 1);
}

static iotc_status_t failed(iotc_recon_t *r, iotc_recon_why_t why, iotc_status_t status)
{
    if (IOTC_LOG_ON(IOTC_LOG_ERROR)) {
        log_why(r, IOTC_LOG_ERROR, IOTC_LOG_RECON_FAILED, why);
    }
    return status;
}

/* A message over the server's Maximum Packet Size: said once a
 * connection, with its size and the limit. It is lost, as QoS 0 allows,
 * and tried again at the resend time; never cut down to fit (CLOUD-8). */
static void server_too_small(iotc_recon_t *r, size_t len, uint32_t limit)
{
    if (r->too_small_said) {
        return;
    }
    r->too_small_said = true;
    if (IOTC_LOG_ON(IOTC_LOG_ERROR)) {
        const iotc_log_field_t f[3] = {
            IOTC_F_NAME(IOTC_KEY_RECON_WHY, (uint32_t)IOTC_RECON_WHY_SERVER_TOO_SMALL),
            IOTC_F_U32(IOTC_KEY_BYTES, (uint32_t)len),
            IOTC_F_U32(IOTC_KEY_LIMIT, limit),
        };

        iotc_log(r->c, IOTC_LOG_ERROR, IOTC_LOG_RECON_FAILED, f, 3);
    }
}

static void ignored(iotc_recon_t *r, iotc_recon_why_t why)
{
    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        log_why(r, IOTC_LOG_WARN, IOTC_LOG_RECON_IGNORED, why);
    }
}

/* recon.applied, or recon.refused with why: a content and what became of it. */
static void log_content(iotc_recon_t *r, iotc_log_level_t level, iotc_log_id_t id, const char *domain,
                        uint32_t schema, size_t len, iotc_recon_why_t why)
{
    const iotc_log_field_t f[4] = {
        IOTC_F_STR(IOTC_KEY_DOMAIN, domain),
        IOTC_F_U32(IOTC_KEY_SCHEMA, schema),
        IOTC_F_U32(IOTC_KEY_BYTES, len),
        IOTC_F_NAME(IOTC_KEY_RECON_WHY, (uint32_t)why),
    };

    iotc_log(r->c, level, id, f, id == IOTC_LOG_RECON_REFUSED ? 4U : 3U);
}

static void log_message(iotc_recon_t *r, iotc_log_id_t id, recon_type_t type, size_t len, bool queued)
{
    const iotc_log_field_t f[3] = {
        IOTC_F_NAME(IOTC_KEY_MSG, (uint32_t)type),
        IOTC_F_U32(IOTC_KEY_BYTES, len),
        IOTC_F_BOOL(IOTC_KEY_QUEUED, queued),
    };

    iotc_log(r->c, IOTC_LOG_INFO, id, f, id == IOTC_LOG_RECON_SENT ? 3U : 2U);
}

/* --- How often (CMD-4; api-design.md, section 62) --------------------------------------- */

/* The whole periods of every since *since, most at most; *since moves on
 * with them. No timer of its own: it is asked when something happens. */
static uint32_t periods(uint32_t *since, uint32_t now, uint32_t every, uint32_t most)
{
    uint32_t n = (now - *since) / every;

    *since += n * every;
    return n < most ? n : most;
}

/* What the time since has saved up, for each domain and for the answers.
 * While all are full the time stands at now, so the wait for the next begins
 * with the first that is used. The domains share one time: while one of them
 * waits, another may get its next one early, and so 21 at once. */
static void save_up(iotc_recon_t *r, uint32_t now)
{
    uint32_t n = periods(&r->change_ms, now, r->cfg.change_every_ms, RECON_CHANGES + 1U);
    bool full = true;

    for (size_t i = 0; i < RECON_MAX_DOMAINS; i++) {
        int32_t left = r->changes[i] + (int32_t)n;

        r->changes[i] = (int8_t)(left < RECON_CHANGES ? left : RECON_CHANGES);
        full = full && left >= RECON_CHANGES;
    }
    if (full) {
        r->change_ms = now;
    }
    n = r->answers + periods(&r->answer_ms, now, RECON_ANSWER_EVERY_MS, RECON_ANSWERS);
    if (n >= RECON_ANSWERS) {
        n = RECON_ANSWERS;
        r->answer_ms = now;
    }
    r->answers = (uint8_t)n;
}

/* One change more of the domain in slot. With none left only the one that
 * switches it off, in place of the next: so nobody can keep it on by using
 * up the others. And only once, or off would be written without end where
 * storage refuses it. */
static bool may_change(void *ctx, unsigned slot, const char *domain, bool off)
{
    iotc_recon_t *r = ctx;
    uint32_t now = iotc_module_now(r->c);

    if (r->changes[slot] > (off ? -1 : 0)) {
        r->changes[slot]--;
        return true;
    }
    if (IOTC_LOG_ON(IOTC_LOG_WARN) && (!r->waits || now - r->dropped_said_ms >= RECON_SAY_MS)) {
        const iotc_log_field_t f[2] = {
            IOTC_F_NAME(IOTC_KEY_RECON_WHY, (uint32_t)IOTC_RECON_WHY_TOO_OFTEN),
            IOTC_F_STR(IOTC_KEY_DOMAIN, domain),
        };

        iotc_log(r->c, IOTC_LOG_WARN, IOTC_LOG_RECON_IGNORED, f, 2);
        r->dropped_said_ms = now;
    }
    r->dropped_ms = now;
    r->waits = true;
    iotc_module_set_config_waits(r->c, true);
    return false;
}

/* The device's domains: the client's own (recon_own.h), then the
 * application's. */
static size_t domains(const iotc_recon_t *r)
{
    return RECON_OWN_DOMAINS + r->cfg.n_domains;
}

static const iotc_recon_domain_t *domain_at(const iotc_recon_t *r, size_t i)
{
    return i < RECON_OWN_DOMAINS ? &recon_own_domains[i] : &r->cfg.domains[i - RECON_OWN_DOMAINS];
}

/* The context its handlers take: the client's own take the module. */
static void *ctx_at(iotc_recon_t *r, size_t i)
{
    return i < RECON_OWN_DOMAINS ? (void *)r : domain_at(r, i)->ctx;
}

/* The index of the domain, or domains(r). */
static size_t domain_of(const iotc_recon_t *r, const char *name)
{
    size_t i = 0;

    while (i < domains(r) && strcmp(domain_at(r, i)->name, name) != 0) {
        i++;
    }
    return i;
}

/* --- The device's hooks ------------------------------------------------------------ */

// cppcheck-suppress constParameterCallback ; the device's hook type
static bool valid(void *ctx, const char *domain, uint32_t schema, const uint8_t *content, size_t len)
{
    iotc_recon_t *r = ctx;
    size_t i = domain_of(r, domain);
    const iotc_recon_domain_t *d = i < domains(r) ? domain_at(r, i) : NULL;
    /* A domain the firmware no longer has takes nothing. */
    bool ok = d != NULL && (d->valid == NULL || d->valid(ctx_at(r, i), schema, content, len));

    if (!ok && IOTC_LOG_ON(IOTC_LOG_WARN)) {
        log_content(r, IOTC_LOG_WARN, IOTC_LOG_RECON_REFUSED, domain, schema, len,
                    d == NULL ? IOTC_RECON_WHY_NO_DOMAIN : IOTC_RECON_WHY_APP);
    }
    return ok;
}

// cppcheck-suppress constParameterCallback ; the device's hook type
static void rejected(void *ctx, const char *domain, uint32_t schema, size_t len, bool too_large)
{
    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        iotc_recon_t *r = ctx;

        log_content(r, IOTC_LOG_WARN, IOTC_LOG_RECON_REFUSED, domain, schema, len,
                    too_large ? IOTC_RECON_WHY_TOO_LARGE : IOTC_RECON_WHY_INVALID);
    }
}

// cppcheck-suppress constParameterCallback ; the device's hook type
static void random_bytes(void *ctx, uint8_t *out, size_t len)
{
    const iotc_recon_t *r = ctx;

    if (pal_random(iotc_module_pal(r->c), out, len) != IOTC_OK) {
        memset(out, 0, len);   /* the device takes a life of 1 */
    }
}

// cppcheck-suppress constParameterCallback ; the device's hook type
static void apply(void *ctx, const char *domain, uint32_t schema, const uint8_t *content, size_t len)
{
    iotc_recon_t *r = ctx;
    size_t i = domain_of(r, domain);

    if (i < domains(r)) {
        if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
            log_content(r, IOTC_LOG_INFO, IOTC_LOG_RECON_APPLIED, domain, schema, len, IOTC_RECON_WHY_APP);
        }
        domain_at(r, i)->apply(ctx_at(r, i), content, len);
    }
}

static recon_result_t verify(void *ctx, const uint8_t *licence, size_t len, const char *serial, const char *domain,
                             uint64_t now, uint8_t *id, size_t cap, size_t *id_len)
{
    const iotc_recon_t *r = ctx;

    if (r->cfg.verify == NULL) {
        return RECON_E_NOT_ALLOWED;
    }
    return r->cfg.verify(r->cfg.verify_ctx, licence, len, serial, domain, now, id, cap, id_len);
}

static bool send(void *ctx, recon_type_t type, const uint8_t *payload, size_t len)
{
    iotc_recon_t *r = ctx;
    iotc_msg_t msg;
    iotc_status_t status;

    if (r->answers == 0U) {
        return false;   /* owed still: on_step() says until when */
    }
    (void)snprintf(&r->topic[r->prefix_len], sizeof(r->topic) - r->prefix_len, "%s", out_types[type]);
    memset(&msg, 0, sizeof(msg));
    msg.topic = r->topic;
    msg.topic_len = (uint16_t)strlen(r->topic);
    msg.payload = payload;
    msg.payload_len = len;
    status = iotc_module_publish(r->c, &r->m, &msg, NULL);
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        log_message(r, IOTC_LOG_RECON_SENT, type, len, status == IOTC_OK);
    }
    if (status == IOTC_OK) {
        r->answers--;
    }
    uint32_t limit = 0;
    if (status == IOTC_E_TOO_LARGE && iotc_module_over_server(r->c, &msg, &limit)) {
        server_too_small(r, len, limit);
    }
    /* No room now: owed still. Anything else, such as a connection that
     * is gone, is a message lost, as QoS 0 allows: the resend covers it. */
    return status != IOTC_E_FULL;
}

/* A record's name: recon_c, the counters; recon_d<slot>; recon_e<place>;
 * recon_t<slot>, a trial's content before. */
static void record_name(uint32_t id, char *name, size_t cap)
{
    if (id == RECON_ID_COUNTS) {
        (void)snprintf(name, cap, "recon_c");
    } else if (id < RECON_ID_DOMAIN(RECON_MAX_DOMAINS)) {
        (void)snprintf(name, cap, "recon_d%u", (unsigned)(id - RECON_ID_DOMAIN(0)));
    } else if (id < RECON_ID_TRIAL(0)) {
        (void)snprintf(name, cap, "recon_e%u", (unsigned)(id - RECON_ID_DOMAIN(RECON_MAX_DOMAINS)));
    } else {
        (void)snprintf(name, cap, "recon_t%u", (unsigned)(id - RECON_ID_TRIAL(0)));
    }
}

static long read_record(void *ctx, uint32_t id, size_t offset, uint8_t *buf, size_t len)
{
    const iotc_recon_t *r = ctx;
    char name[24];
    size_t got = 0;

    record_name(id, name, sizeof(name));
    if (pal_store_read_at(iotc_module_pal(r->c), name, offset, buf, len, &got) != IOTC_OK) {
        return -1;
    }
    return (long)got;
}

static bool write_record(void *ctx, uint32_t id, const uint8_t *head, size_t head_len, const uint8_t *body,
                         size_t body_len)
{
    const iotc_recon_t *r = ctx;
    char name[24];
    const iotc_blob_t parts[2] = { { head, head_len }, { body, body_len } };

    record_name(id, name, sizeof(name));
    return pal_store_write(iotc_module_pal(r->c), name, parts, body_len > 0U ? 2U : 1U) == IOTC_OK;
}

/* --- What arrives ------------------------------------------------------------------ */

static bool is(const uint8_t *s, size_t len, const char *expected)
{
    return len == strlen(expected) && memcmp(s, expected, len) == 0;
}

/* c2d/{serial}/cfg/<type>: the type is the topic's rest. */
static void on_message(void *ctx, const iotc_rx_msg_t *m)
{
    iotc_recon_t *r = ctx;
    size_t at = r->prefix_len;   /* c2d/ is as long as d2c/ */
    const uint8_t *type = m->topic + at;
    size_t len = m->topic_len > at ? m->topic_len - at : 0U;
    recon_type_t t;

    if (r->state != IOTC_RECON_ONLINE) {
        ignored(r, IOTC_RECON_WHY_NOT_ONLINE);   /* before the full report: the cloud sends again */
        return;
    }
    if (is(type, len, "state/ack")) {
        t = RECON_STATE_ACK;
    } else if (is(type, len, "audit/ack")) {
        t = RECON_AUDIT_ACK;
    } else if (is(type, len, "change")) {
        t = RECON_CHANGE;
    } else if (is(type, len, "fetch")) {
        t = RECON_FETCH;
    } else {
        ignored(r, IOTC_RECON_WHY_TYPE);   /* a type this firmware doesn't know */
        return;
    }
    if (!recon_cbor_check(m->payload, m->payload_len)) {
        ignored(r, IOTC_RECON_WHY_INVALID);
        return;
    }
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        log_message(r, IOTC_LOG_RECON_RECEIVED, t, m->payload_len, true);
    }
    save_up(r, iotc_module_now(r->c));
    recon_receive(&r->dev, t, m->payload, m->payload_len);
}

/* --- Starting from storage --------------------------------------------------------------- */

static const uint8_t empty[] = { 0xa0 };   /* the empty map */

/* What a domain starts with. */
typedef enum {
    CONTENT_KEPT,       /* what storage has, in the firmware's schema */
    CONTENT_CONVERTED,  /* the same, from an older schema (2.7) */
    CONTENT_NEW,        /* storage has none: a new device's */
    CONTENT_UNREAD      /* a new device's, for now: storage has one, not read or not converted */
} content_t;

/* Domain i's content to start with, in r->dev.buf, the scratch buffer or
 * a constant. */
static const uint8_t *start_content(iotc_recon_t *r, size_t i, size_t *len, content_t *what)
{
    const iotc_recon_domain_t *d = domain_at(r, i);
    const uint8_t *initial = d->initial != NULL ? d->initial : empty;
    size_t initial_len = d->initial != NULL ? d->initial_len : sizeof(empty);
    const recon_head_t *h = NULL;
    long got;

    for (int k = 0; k < r->dev.count; k++) {
        if (strcmp(r->dev.domains[k].head.name, d->name) == 0) {
            h = &r->dev.domains[k].head;
        }
    }
    got = h != NULL ? iotc_recon_content(r, d->name, r->dev.buf, sizeof(r->dev.buf)) : -1;
    if (h == NULL || got < 0) {
        *what = h == NULL ? CONTENT_NEW : CONTENT_UNREAD;
        *len = initial_len;
        return initial;
    }
    if (h->schema == d->schema) {
        *what = CONTENT_KEPT;
        *len = (size_t)got;
        return r->dev.buf;
    }
    *what = CONTENT_CONVERTED;
    if (d->convert != NULL) {
        size_t cap = 0;
        uint8_t *scratch = iotc_module_scratch(r->c, &cap);

        if (scratch == NULL) {
            /* After the first step, the client's buffer is in use: the next
             * start converts it. Never the empty map in its place. */
            *what = CONTENT_UNREAD;
            *len = initial_len;
            return initial;
        }
        got = d->convert(ctx_at(r, i), h->schema, r->dev.buf, (size_t)got, scratch,
                         cap < RECON_DOMAIN_BYTES ? cap : RECON_DOMAIN_BYTES);
        if (got >= 0) {
            *len = (size_t)got;
            return scratch;
        }
    }
    *len = sizeof(empty);
    return empty;
}

/* The start from storage: a new block of report numbers, and the
 * firmware's domains at their schemas, new ones added, older ones
 * converted. IOTC_E_INTERNAL if storage refused a write or a read: then
 * nothing may be reported or changed. IOTC_E_ARG for an initial content
 * not valid in its schema, or too many domains. */
static iotc_status_t start_from_storage(iotc_recon_t *r)
{
    bool kept = recon_init(&r->dev, &r->hooks, iotc_serial(r->c)) == RECON_OK;

    for (size_t i = 0; i < domains(r); i++) {
        const iotc_recon_domain_t *d = domain_at(r, i);
        content_t what;
        size_t len;
        const uint8_t *content = start_content(r, i, &len, &what);
        recon_result_t res = RECON_OK;

        if (what == CONTENT_NEW) {
            res = recon_add_domain(&r->dev, d->name, d->schema, content, len);
        } else if (what == CONTENT_CONVERTED) {
            res = recon_update_schema(&r->dev, d->name, d->schema, content, len);
        } else if (what == CONTENT_UNREAD) {
            res = RECON_E_STORAGE;
        }
        if (res == RECON_E_STORAGE) {
            kept = false;   /* the others all the same */
        } else if (res != RECON_OK) {
            return IOTC_E_ARG;
        }
    }
    (void)recon_trial(&r->dev, "mqtt");   /* the client's own; not there if storage refused it */
    return kept ? IOTC_OK : IOTC_E_INTERNAL;
}

/* Each domain's content to the application, logged, as every content
 * applied. */
static void apply_all(iotc_recon_t *r)
{
    for (size_t i = 0; i < domains(r); i++) {
        const iotc_recon_domain_t *d = domain_at(r, i);
        content_t what;
        size_t len;
        const uint8_t *content = start_content(r, i, &len, &what);

        apply(r, d->name, d->schema, content, len);
    }
}

/* A warning if storage had damaged records: flash that fails. */
static void log_started(iotc_recon_t *r)
{
    if (IOTC_LOG_ON(r->dev.damaged > 0U ? IOTC_LOG_WARN : IOTC_LOG_INFO)) {
        const iotc_log_field_t f[3] = {
            IOTC_F_U32(IOTC_KEY_DOMAINS, r->dev.count),
            IOTC_F_U32(IOTC_KEY_BLOCK, r->dev.counts.report_block),
            IOTC_F_U32(IOTC_KEY_DAMAGED, r->dev.damaged),
        };

        iotc_log(r->c, r->dev.damaged > 0U ? IOTC_LOG_WARN : IOTC_LOG_INFO, IOTC_LOG_RECON_STARTED, f, 3);
    }
}

/* Storage refused the start's writes: again after wait_ms. */
static void wait_for_storage(iotc_recon_t *r, uint32_t now, uint32_t wait_ms)
{
    r->storage_wait_ms = wait_ms;
    r->storage_ms = now + wait_ms;
    (void)failed(r, IOTC_RECON_WHY_STORAGE, IOTC_E_INTERNAL);
}

/* The start again. Storage takes it: the module goes on, with a full
 * report on the connection there is, or on the next. */
static void retry_storage(iotc_recon_t *r, uint32_t now)
{
    if (start_from_storage(r) != IOTC_OK) {
        wait_for_storage(r, now,
                         r->storage_wait_ms < IOTC_RECON_STORAGE_MAX_MS / 2U ? r->storage_wait_ms * 2U
                                                                            : IOTC_RECON_STORAGE_MAX_MS);
        return;
    }
    r->storage_wait_ms = 0;
    apply_all(r);
    log_started(r);
}

/* --- The module's hooks ------------------------------------------------------------- */

static void subscribe(iotc_recon_t *r, uint32_t now)
{
    r->subscribe = iotc_module_subscribe(r->c, &r->sub) == IOTC_E_FULL;   /* IOTC_E_STATE: held, or on its way */
    r->subscribe_ms = now + RECON_RETRY_MS;
}

/* The connection works with the mqtt domain's content: what is on trial
 * passes (30.3). A write storage refused leaves it on trial, to pass at
 * the next. */
static void passed(iotc_recon_t *r)
{
    (void)recon_answered(&r->dev);
    r->passed = true;
    r->failures = 0;
}

static void on_connected(iotc_module_t *m, bool session_present)
{
    iotc_recon_t *r = recon_of(m);
    iotc_conn_info_t info;

    (void)session_present;
    r->accepted = true;
    r->too_small_said = false;   /* a new server, or the same with new limits */
    if (!r->with_registration) {
        passed(r);   /* nothing answers: the connection is the proof */
    }
    iotc_module_conn_info(r->c, &info);
    if (!info.server_wildcards) {
        /* cfg/# can't be had: no configuration on this connection, said
         * once, rather than a subscription asked for again for good. */
        (void)failed(r, IOTC_RECON_WHY_NO_WILDCARDS, IOTC_E_STATE);
        return;
    }
    set_state(r, IOTC_RECON_SUBSCRIBING);
    subscribe(r, iotc_module_now(r->c));
}

static void on_disconnected(iotc_module_t *m)
{
    iotc_recon_t *r = recon_of(m);

    recon_disconnect(&r->dev);
    set_state(r, IOTC_RECON_OFFLINE);
    r->answered = false;
    r->subscribe = false;
    r->owed = false;
}

/* An attempt's end that the mqtt domain's content may be to blame for:
 * past TLS, so not the network's nor the device's identity, and before
 * the CONNECT was accepted, as only the CONNECT carries the domain's
 * keep-alive (30.2, 30.4; #8). A connection accepted and lost after is
 * the network's or the server's: counted, it would let a flaky network,
 * or a server in an attacker's hands, take a good change back. */
static bool counts(const iotc_recon_t *r, iotc_reason_t why)
{
    if (r->accepted) {
        return false;
    }
    switch (why) {
    case IOTC_REASON_CONNACK_REFUSED:
    case IOTC_REASON_CONNACK_TIMEOUT:
    case IOTC_REASON_LOST:
    case IOTC_REASON_PING_TIMEOUT:
    case IOTC_REASON_SERVER_DISCONNECT:
    case IOTC_REASON_REFUSED:
        return true;
    default:
        return false;
    }
}

/* So many attempts not accepted, over so long: the mqtt domain back to
 * what worked, applied at once, for the next attempt (RCN-22). Said at
 * error level, with what led to it: a server can cause each of them, so
 * many devices falling back on one broker at once point at the broker. */
static void fall_back(iotc_recon_t *r, uint32_t span_ms)
{
    uint32_t back = 0;
    uint32_t failures = r->failures;
    recon_fallback_t level = recon_fall_back(&r->dev, "mqtt", NULL, 0, &back);

    r->failures = 0;   /* the content before gets its tries; none for the device's own */
    if (level != RECON_FALLBACK_NONE && IOTC_LOG_ON(IOTC_LOG_ERROR)) {
        const iotc_log_field_t f[6] = {
            IOTC_F_STR(IOTC_KEY_DOMAIN, "mqtt"),
            IOTC_F_NAME(IOTC_KEY_FALLBACK, (uint32_t)level),
            IOTC_F_U32(IOTC_KEY_REJECTED, back),
            IOTC_F_U32(IOTC_KEY_FAILURES, failures),
            IOTC_F_NAME(IOTC_KEY_REASON, (uint32_t)r->last_failure),
            IOTC_F_U32(IOTC_KEY_MS, span_ms),
        };

        iotc_log(r->c, IOTC_LOG_ERROR, IOTC_LOG_RECON_FALLBACK, f, 6);
    }
}

/* An attempt that ended: counted if the content may be to blame, and the
 * content taken back once enough of them span long enough. */
static void attempt_ended(iotc_recon_t *r, iotc_reason_t why)
{
    uint32_t now = iotc_module_now(r->c);

    if (r->passed) {
        r->failures = 0;
        return;
    }
    if (!counts(r, why)) {
        return;
    }
    if (r->failures == 0U) {
        r->first_failure_ms = now;
    }
    if (r->failures < IOTC_MQTT_FALLBACK_TRIES) {
        r->failures++;
    }
    r->last_failure = why;
    if (r->failures >= IOTC_MQTT_FALLBACK_TRIES && now - r->first_failure_ms >= r->cfg.fallback_span_ms) {
        fall_back(r, now - r->first_failure_ms);
    }
}

static void on_event(iotc_module_t *m, const iotc_event_t *e)
{
    iotc_recon_t *r = recon_of(m);

    if (e->type == IOTC_EV_DISCONNECTED) {
        attempt_ended(r, e->u.disconnected.reason);
        r->passed = false;
        r->accepted = false;
    }

    if (e->type == IOTC_EV_SUBSCRIBED && !e->u.subscription.ok && e->u.subscription.sub == &r->sub &&
        r->state != IOTC_RECON_OFFLINE) {
        if (e->u.subscription.why == IOTC_FAIL_TOO_LARGE || e->u.subscription.why == IOTC_FAIL_NOT_ALLOWED) {
            /* The server's limits: it can't pass on this connection. Said
             * once, and not asked again on it; the next tries (MQTT-11). */
            (void)failed(r,
                         e->u.subscription.why == IOTC_FAIL_TOO_LARGE ? IOTC_RECON_WHY_SERVER_TOO_SMALL
                                                                      : IOTC_RECON_WHY_NOT_ALLOWED,
                         IOTC_E_STATE);
            return;
        }
        r->subscribe = true;   /* again after a while: refused, it never reports */
        r->subscribe_ms = iotc_module_now(r->c) + r->cfg.resend_ms;
    }
}

static uint32_t earlier(uint32_t deadline, uint32_t t)
{
    return (int32_t)(t - deadline) < 0 ? t : deadline;
}

static uint32_t on_step(iotc_module_t *m, uint32_t now)
{
    iotc_recon_t *r = recon_of(m);
    uint32_t deadline = now + RECON_IDLE_MS;

    save_up(r, now);
    if (r->waits) {
        if (now - r->dropped_ms >= r->cfg.change_every_ms) {
            r->waits = false;   /* and a step at once, for the health report */
            iotc_module_set_config_waits(r->c, false);
            deadline = now;
        } else {
            deadline = earlier(deadline, r->dropped_ms + r->cfg.change_every_ms);
        }
    }
    if (r->storage_wait_ms != 0U) {
        if ((int32_t)(now - r->storage_ms) >= 0) {
            retry_storage(r, now);
        }
        if (r->storage_wait_ms != 0U) {
            deadline = earlier(deadline, r->storage_ms);
        }
    }
    if (r->state == IOTC_RECON_OFFLINE) {
        return deadline;
    }
    if (r->subscribe) {
        if ((int32_t)(now - r->subscribe_ms) >= 0) {
            subscribe(r, now);
        }
        if (r->subscribe) {
            deadline = earlier(deadline, r->subscribe_ms);
        }
    }
    /* Once the cloud's answers can come, and it has answered the
     * registration, with the device's limits and state's digest, stored or
     * hold; or, without registration, once the gate is open: the full
     * report. Not while storage refuses the start's writes: a report's
     * number not kept would be used again, and the cloud drops it as a
     * late copy. */
    if (r->state == IOTC_RECON_SUBSCRIBING && r->storage_wait_ms == 0U && iotc_module_subscribed(r->c, &r->sub) &&
        (r->answered || iotc_module_gate_open(r->c))) {
        set_state(r, IOTC_RECON_ONLINE);
        recon_connect(&r->dev);
        r->resend_ms = now + r->cfg.resend_ms;
    }
    if (r->state != IOTC_RECON_ONLINE) {
        return deadline;
    }
    if ((int32_t)(now - r->resend_ms) >= 0) {
        (void)recon_resend(&r->dev);
        r->resend_ms = now + r->cfg.resend_ms;
    }
    deadline = earlier(deadline, r->resend_ms);
    if (r->answers != 0U) {   /* else no message is made: each takes a number */
        r->owed = !recon_flush(&r->dev);
    }
    if (r->answers == 0U) {
        deadline = earlier(deadline, r->answer_ms + RECON_ANSWER_EVERY_MS);
    } else if (r->owed) {
        r->retry_ms = now + RECON_RETRY_MS;
        deadline = earlier(deadline, r->retry_ms);
    }
    return deadline;
}

/* --- Starting ------------------------------------------------------------------------ */

static bool name_ok(const char *name)
{
    size_t len = name != NULL ? strlen(name) : 0U;

    if (len == 0U || len > RECON_NAME_BYTES || name[0] < 'a' || name[0] > 'z') {
        return false;
    }
    return strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_") == len;
}

static bool config_ok(const iotc_recon_config_t *cfg)
{
    if (cfg->n_domains > RECON_MAX_DOMAINS - RECON_OWN_DOMAINS || (cfg->n_domains != 0U && cfg->domains == NULL) ||
        cfg->resend_ms > INT32_MAX || cfg->fallback_span_ms > INT32_MAX ||
        cfg->storage_retry_ms > IOTC_RECON_STORAGE_MAX_MS || cfg->change_every_ms > RECON_CHANGE_EVERY_S * 1000U) {
        return false;
    }
    for (size_t i = 0; i < cfg->n_domains; i++) {
        const iotc_recon_domain_t *d = &cfg->domains[i];

        if (!name_ok(d->name) || d->apply == NULL || d->schema == 0U ||
            (d->initial != NULL && d->initial_len > RECON_DOMAIN_BYTES)) {
            return false;
        }
        for (size_t k = 0; k < i; k++) {
            if (strcmp(cfg->domains[k].name, d->name) == 0) {
                return false;
            }
        }
        for (size_t k = 0; k < RECON_OWN_DOMAINS; k++) {
            if (strcmp(recon_own_domains[k].name, d->name) == 0) {
                return false;   /* the client's own */
            }
        }
    }
    return true;
}

/* The topics within the profile's limits; the largest message the device
 * sends within the send buffer, and the largest change within the
 * receive buffer. */
static iotc_status_t sizes_ok(iotc_recon_t *r)
{
    const char *serial = iotc_serial(r->c);
    char longest[IOTC_RECON_TOPIC_LEN];
    iotc_conn_info_t info;
    iotc_msg_t msg;
    int n = snprintf(r->filter, sizeof(r->filter), "c2d/%s/cfg/#", serial);
    int k = snprintf(r->topic, sizeof(r->topic), "d2c/%s/cfg/", serial);

    if (n < 0 || (size_t)n >= sizeof(r->filter) || k < 0 || (size_t)k + sizeof("content") > sizeof(r->topic)) {
        return IOTC_E_TOO_LARGE;
    }
    r->prefix_len = (size_t)k;
    (void)snprintf(longest, sizeof(longest), "c2d/%s/cfg/audit/ack", serial);
    if (!iotc_module_topic_ok(r->c, r->filter, strlen(r->filter), true) ||
        !iotc_module_topic_ok(r->c, longest, strlen(longest), false)) {
        return IOTC_E_TOO_LARGE;
    }
    (void)snprintf(&r->topic[k], sizeof(r->topic) - (size_t)k, "content");
    memset(&msg, 0, sizeof(msg));
    msg.topic = r->topic;
    msg.topic_len = (uint16_t)strlen(r->topic);
    msg.payload = r->dev.buf;
    msg.payload_len = RECON_MAX_PACKET;
    if (iotc_module_check_publish(r->c, &msg) != IOTC_OK) {
        return IOTC_E_TOO_LARGE;
    }
    iotc_module_conn_info(r->c, &info);
    if (strlen(longest) + RECON_DOMAIN_BYTES + RECON_IN_OVERHEAD > info.max_packet) {
        return IOTC_E_TOO_LARGE;
    }
    return IOTC_OK;
}

iotc_status_t iotc_recon_init(iotc_recon_t *r, iotc_t *c, const iotc_recon_config_t *cfg)
{
    iotc_status_t status;

    if (r == NULL || c == NULL || cfg == NULL) {
        return IOTC_E_ARG;
    }
    if (iotc_serial(c)[0] == '\0') {
        return IOTC_E_STATE;   /* before iotc_init() */
    }
    memset(r, 0, sizeof(*r));
    r->c = c;
    iotc_module_mqtt_settings(c, &r->builtin);   /* what the mqtt domain leaves out */
    if (!config_ok(cfg)) {
        return failed(r, IOTC_RECON_WHY_CONFIG, IOTC_E_ARG);
    }
    r->cfg = *cfg;
    if (r->cfg.resend_ms == 0U) {
        r->cfg.resend_ms = IOTC_RECON_RESEND_MS;
    }
    if (r->cfg.fallback_span_ms == 0U) {
        r->cfg.fallback_span_ms = IOTC_MQTT_FALLBACK_SPAN_MS;
    }
    if (r->cfg.storage_retry_ms == 0U) {
        r->cfg.storage_retry_ms = IOTC_RECON_STORAGE_MIN_MS;
    }
    if (r->cfg.change_every_ms == 0U) {
        r->cfg.change_every_ms = RECON_CHANGE_EVERY_S * 1000U;
    }
    memset(r->changes, RECON_CHANGES, sizeof(r->changes));
    r->answers = RECON_ANSWERS;   /* full, as the changes: save_up() sets the times */
    status = sizes_ok(r);
    if (status != IOTC_OK) {
        return failed(r, IOTC_RECON_WHY_TOO_LARGE, status);
    }

    r->hooks.ctx = r;
    r->hooks.hash = recon_psa_hash;
    r->hooks.valid = valid;
    r->hooks.verify = verify;
    r->hooks.send = send;
    r->hooks.apply = apply;
    r->hooks.read = read_record;
    r->hooks.write = write_record;
    r->hooks.random = random_bytes;
    r->hooks.rejected = rejected;
    r->hooks.may_change = may_change;
    status = start_from_storage(r);
    if (status == IOTC_E_ARG) {
        return failed(r, IOTC_RECON_WHY_INITIAL, status);
    }
    apply_all(r);
    if (status == IOTC_OK) {
        log_started(r);
    } else {
        wait_for_storage(r, pal_now_ms(iotc_module_pal(c)), r->cfg.storage_retry_ms);
    }

    r->sub.filter = r->filter;
    r->sub.on_message = on_message;
    r->sub.ctx = r;
    r->m.name = "recon";
    r->m.on_connected = on_connected;
    r->m.on_disconnected = on_disconnected;
    r->m.on_event = on_event;
    r->m.on_step = on_step;
    r->state = IOTC_RECON_OFFLINE;   /* not logged: the state it starts in */
    return iotc_attach(c, &r->m);
}

/* --- The application's ------------------------------------------------------------------ */

static void answered(void *ctx)
{
    iotc_recon_t *r = ctx;

    if (r->state != IOTC_RECON_OFFLINE) {
        r->answered = true;   /* the next step sends the full report */
    }
    passed(r);
}

iotc_reg_model_t iotc_recon_model(iotc_recon_t *r)
{
    iotc_reg_model_t model = { iotc_recon_announce, NULL, r, answered };

    r->with_registration = true;

    return model;
}

iotc_status_t iotc_recon_announce(iotc_json_writer_t *w, void *ctx)
{
    static const char hex[] = "0123456789abcdef";
    iotc_recon_t *r = ctx;
    uint8_t digest[RECON_HASH_BYTES];
    char state[(2 * RECON_HASH_BYTES) + 1];

    iotc_json_str(w, "model", "recon");
    iotc_json_u32(w, "domains", RECON_MAX_DOMAINS);
    iotc_json_u32(w, "domain_bytes", RECON_DOMAIN_BYTES);
    iotc_json_bool(w, "local_edits", RECON_LOCAL_EDITS != 0);
    iotc_json_u32(w, "audit_events", RECON_AUDIT_EVENTS);
    iotc_json_u32(w, "max_packet", RECON_MAX_PACKET);
    if (r == NULL || r->c == NULL) {
        return IOTC_OK;   /* the limits alone: no module, or not started */
    }
    if (!recon_state_digest(&r->dev, digest)) {
        return IOTC_E_TOO_LARGE;
    }
    size_t at = 0;
    for (size_t i = 0; i < sizeof(digest); i++) {
        state[at++] = hex[digest[i] >> 4];
        state[at++] = hex[digest[i] & 0x0FU];
    }
    state[at] = '\0';
    iotc_json_str(w, "state", state);   /* RCN-4: for the cloud to compare */
    return IOTC_OK;
}

recon_result_t iotc_recon_local_edit(iotc_recon_t *r, const char *domain, const uint8_t *content, size_t len,
                                     const uint8_t *licence, size_t licence_len, uint64_t now, int32_t reason)
{
    recon_result_t res = RECON_E_STORAGE;   /* the start's writes refused: it couldn't be kept */

    if (r->storage_wait_ms == 0U) {
        res = recon_local_edit(&r->dev, domain, content, len, licence, licence_len, now, reason);
    }

    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[2] = {
            IOTC_F_STR(IOTC_KEY_DOMAIN, domain),
            IOTC_F_NAME(IOTC_KEY_RECON_RESULT, (uint32_t)res),
        };

        iotc_log(r->c, res == RECON_OK ? IOTC_LOG_INFO : IOTC_LOG_WARN, IOTC_LOG_RECON_EDIT, f, 2);
    }
    if (res == RECON_OK) {
        pal_wake(iotc_module_pal(r->c));   /* the report and the event, at the next step */
    }
    return res;
}

long iotc_recon_content(iotc_recon_t *r, const char *domain, uint8_t *buf, size_t cap)
{
    return recon_read_content(&r->dev, domain, buf, cap);
}

iotc_recon_state_t iotc_recon_state(const iotc_recon_t *r)
{
    return r->state;
}
