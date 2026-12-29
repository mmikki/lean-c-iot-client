/*
 * The forwarding module (iotc_fwd.h; architecture section 11; api-design
 * section 18): a module of the client that carries messages between a
 * local MQTT broker and the cloud, by rules.
 *
 * Up, local to cloud (architecture 11.3): a QoS 1 message takes one of
 * the window's slots until the cloud acknowledges it, and only then is it
 * acknowledged to the local broker, so a crash loses nothing. QoS 0 has a
 * small pool of its own, and is dropped while the cloud stalls.
 *
 * Down, cloud to local (11.4): a message is copied into the down buffer,
 * and stays there until the local broker has it.
 *
 * Everything runs in the client's loop: the hooks, the subscription's
 * callback and the domain's. Only the counters are read from other tasks,
 * through a copy taken under the PAL's lock.
 */
#include <stdio.h>
#include <string.h>

#include "iotc/iotc_fwd.h"
#include "iotc_pal.h"
#include "local_leg.h"
#include "recon_psa.h"
#include "rules.h"

#define QOS0_BUFFERS 4U                 /* the QoS 0 pool (FWD-16) */
#define PROPS_ALLOWANCE (256U + IOTC_CONTENT_TYPE_MAX)   /* the local broker's properties on a publish */
#define LOCAL_READ_MAX 1024U            /* one read a step, so the client sends between (PoC-3, finding 39) */
#define BACKOFF_MIN_MS 500U
#define BACKOFF_MAX_MS 30000U
#define OPEN_TIMEOUT_MS 5000U
#define NS_MAX IOTC_TOPIC_MAX           /* a namespace, {serial} filled in */

/* --- Memory ---------------------------------------------------------------- */

typedef enum {
    SLOT_FREE,
    SLOT_WAITING,       /* to publish to the cloud */
    SLOT_IN_CLOUD,      /* published: its IOTC_EV_PUBLISHED will come */
    SLOT_CLOUD_DONE     /* the cloud has it; the local PUBACK waits for the broker to send it again */
} slot_state_t;

/* An up message in the window (QoS 1) or the QoS 0 pool. */
typedef struct {
    uint8_t state;
    uint8_t qos;
    bool retain;
    bool local_live;            /* delivered on this local connection: its PUBACK can go */
    bool set_aside;             /* waits for the next connection: over this one's Maximum Packet Size,
                                 * or retained and this one keeps none */
    uint16_t local_id;          /* the local packet ID; 0: nothing to acknowledge */
    uint16_t topic_len;
    uint32_t id;                /* the client's publish */
    uint32_t seq;               /* arrival order */
    uint32_t t0;                /* local receipt */
    size_t payload_len;
    uint8_t *payload;           /* max_message bytes in the block */
    uint32_t expiry_s;          /* the message expiry at receipt; 0: none (FWD-13) */
    iotc_props_t props;         /* as published: the client keeps a pointer to it */
    char rule[IOTC_FWD_NAME_MAX + 1U];
    char topic[IOTC_TOPIC_MAX];
    char content_type[IOTC_CONTENT_TYPE_MAX];
} up_t;

typedef enum {
    DOWN_UNSENT,
    DOWN_IN_FLIGHT,     /* QoS 1, with its local packet ID */
    DOWN_DEAD
} down_state_t;

/* A down message's header in the down buffer, followed by its topic, its
 * payload and its content type; copied in and out, so it needs no
 * alignment. */
typedef struct {
    uint32_t size;              /* the whole entry */
    uint32_t payload_len;
    uint32_t expiry_s;          /* the message expiry at receipt; 0: none (FWD-13) */
    uint32_t t0;                /* receipt */
    uint16_t ct_len;
    uint8_t payload_format;
    bool has_ct;
    uint16_t topic_len;
    uint16_t packet_id;
    uint8_t qos;
    uint8_t state;
    bool retain;
    bool sent_here;             /* in flight on this local connection */
    char rule[IOTC_FWD_NAME_MAX + 1U];
} down_hdr_t;

typedef enum {
    LINK_DOWN,
    LINK_OPENING,
    LINK_UP
} link_t;

struct iotc_fwd_mem {
    iotc_leg_t leg;
    const iotc_fwd_transport_t *t;
    link_t link;
    uint32_t link_at;           /* DOWN: when to open; OPENING: when it began */
    uint32_t backoff_ms;
    iotc_fwd_local_state_t logged_state;
    bool had_session;
    iotc_fwd_local_why_t last_why;  /* the last end logged */
    bool session_present;       /* the last CONNACK's */
    bool overrun;               /* a QoS 1 message found no slot: end the connection */
    bool over_server_said;      /* fwd.over_server, on this connection */
    bool too_large_said;        /* fwd.too_large, on this connection */
    char local_filter[NS_MAX + 2U];

    /* Rules: two sets, the one in use and the one being checked. */
    iotc_fwd_rules_t rules[2];
    iotc_fwd_counts_t *counts[2];
    uint8_t cur;

    /* Up. */
    up_t *slots;                /* the window */
    up_t q0[QOS0_BUFFERS];
    uint16_t *acks;             /* local PUBACKs to send: window of them */
    uint16_t n_acks;
    uint32_t seq;
    bool window_was_full;
    uint32_t window_full_since;
    bool q0_hold;               /* QoS 0 waits for a round trip after the window was full, */
    uint32_t q0_hold_until;     /* until then */
    bool stalled;
    iotc_fwd_stall_t stall_cause;   /* the stall's cause now */
    iotc_fwd_stall_t stall_first;   /* what began it */
    uint32_t stall_since;
    uint32_t cause_since;           /* when the cause now began */
    uint32_t stall_ms[IOTC_FWD_STALLS];   /* this stall's time, by cause */
    uint32_t rate_since;
    uint16_t rate_count;
    uint32_t rate_again;        /* a rate stall: when there is room again */
    bool subscribe;             /* the down subscription to make, when the queue has room */
    bool queued;                /* a publish queued in this step: the client has work now */

    /* Down. */
    uint8_t *down;
    size_t down_end;            /* bytes in use, dead entries included */
    size_t down_live;           /* bytes of entries not dead */
    char *scratch;              /* max_message bytes: a target being built */

    char ns_up[NS_MAX];         /* the cloud's up namespace, {serial} filled in */
    size_t ns_up_len;
    char ns_down[NS_MAX];       /* the cloud's down namespace */
    size_t ns_down_len;

    uint32_t now;               /* the step's time, for the callbacks */
    iotc_fwd_stats_t st;        /* the loop's; copied to f->stats under the lock */
};

#define ALIGN(n) (((n) + (sizeof(void *) * 2U) - 1U) & ~((sizeof(void *) * 2U) - 1U))

typedef struct {
    size_t mem, rules, counts, slots, payloads, q0, rx, tx, out_ids, acks, down, scratch, total;
} layout_t;

static size_t rx_size(const iotc_fwd_config_t *cfg)
{
    return (size_t)cfg->max_message + IOTC_LEG_PUBLISH_OVERHEAD + PROPS_ALLOWANCE;
}

static size_t tx_size(const iotc_fwd_config_t *cfg)
{
    return (size_t)cfg->max_message + IOTC_LEG_PUBLISH_OVERHEAD + IOTC_LEG_PROPS_MAX + IOTC_LEG_TX_SPARE;
}

static void plan(const iotc_fwd_config_t *cfg, layout_t *l)
{
    size_t at = 0;

#define PLACE(field, bytes) do { l->field = at; at += ALIGN(bytes); } while (0)
    PLACE(mem, sizeof(struct iotc_fwd_mem));
    PLACE(rules, (size_t)2 * cfg->max_rules * sizeof(iotc_fwd_rule_t));
    PLACE(counts, (size_t)2 * cfg->max_rules * sizeof(iotc_fwd_counts_t));
    PLACE(slots, (size_t)cfg->window * sizeof(up_t));
    PLACE(payloads, ((size_t)cfg->window + QOS0_BUFFERS) * cfg->max_message);
    PLACE(q0, 0);
    PLACE(rx, rx_size(cfg));
    PLACE(tx, tx_size(cfg));
    PLACE(out_ids, (size_t)cfg->window * sizeof(uint16_t));
    PLACE(acks, (size_t)cfg->window * sizeof(uint16_t));
    PLACE(down, cfg->down_buffer);
    PLACE(scratch, cfg->max_message);
#undef PLACE
    l->total = at;
}

/* --- Configuration -------------------------------------------------------- */

static void defaults(iotc_fwd_config_t *c)
{
    static const char *const ns_defaults[4] = { "cloud/out/", "cloud/in/", "d2c/{serial}/fwd/", "c2d/{serial}/fwd/" };
    const char **ns[4] = { &c->ns.local_up, &c->ns.local_down, &c->ns.cloud_up, &c->ns.cloud_down };

    c->client_id = c->client_id != NULL ? c->client_id : "iotc-forwarder";
    c->keep_alive_s = c->keep_alive_s != 0U ? c->keep_alive_s : 60U;
    c->session_expiry_s = c->session_expiry_s != 0U ? c->session_expiry_s : 604800U;
    c->window = c->window != 0U ? c->window : 16U;
    c->down_buffer = c->down_buffer != 0U ? c->down_buffer : 262144U;
    c->max_message = c->max_message != 0U ? c->max_message : 16384U;
    c->max_rules = c->max_rules != 0U ? c->max_rules : 32U;
    c->app_reserved_slots = c->app_reserved_slots != 0U ? c->app_reserved_slots : 1U;
    c->stall_report_ms = c->stall_report_ms != 0U ? c->stall_report_ms : 100U;
    for (size_t i = 0; i < 4U; i++) {
        if (*ns[i] == NULL) {
            *ns[i] = ns_defaults[i];
        }
    }
}

/* A namespace: ends with '/', no wildcard, no empty level. */
static bool ns_ok(const char *ns)
{
    size_t n = strlen(ns);

    if (n < 2U || ns[n - 1U] != '/' || ns[0] == '/' || strstr(ns, "//") != NULL) {
        return false;
    }
    return strpbrk(ns, "+#") == NULL;
}

/* The cloud's namespace: prefix, as "d2c/{serial}/", then anything
 * without braces; {serial} filled in. */
static bool cloud_ns(const char *ns, const char *prefix, const char *serial, char *out, size_t *out_len)
{
    size_t p = strlen(prefix);
    size_t s = strlen(serial);
    size_t rest;

    if (!ns_ok(ns) || strncmp(ns, prefix, p) != 0 || strpbrk(&ns[p], "{}") != NULL) {
        return false;
    }
    rest = strlen(&ns[p]);
    if (4U + s + 1U + rest >= NS_MAX) {
        return false;
    }
    memcpy(out, prefix, 4);                     /* "d2c/" or "c2d/" */
    memcpy(&out[4], serial, s);
    out[4U + s] = '/';
    memcpy(&out[5U + s], &ns[p], rest);
    *out_len = 5U + s + rest;
    out[*out_len] = '\0';
    return true;
}

static bool starts(const char *s, size_t len, const char *prefix, size_t p_len)
{
    return len >= p_len && memcmp(s, prefix, p_len) == 0;
}

static void log_failed(iotc_t *c, iotc_fwd_why_t why, uint32_t limit)
{
    if (IOTC_LOG_ON(IOTC_LOG_ERROR)) {
        const iotc_log_field_t f[2] = {
            IOTC_F_NAME(IOTC_KEY_FWD_WHY, (uint32_t)why),
            IOTC_F_U32(IOTC_KEY_LIMIT, limit),
        };

        iotc_log(c, IOTC_LOG_ERROR, IOTC_LOG_FWD_FAILED, f, limit != 0U ? 2U : 1U);
    }
}

size_t iotc_fwd_memory(const iotc_fwd_config_t *cfg)
{
    iotc_fwd_config_t c;
    layout_t l;

    if (cfg == NULL) {
        return 0;
    }
    c = *cfg;
    defaults(&c);
    if (c.max_rules > IOTC_FWD_RULES_MAX || c.max_message > (16U << 20) || c.down_buffer > (1U << 30)) {
        return 0;
    }
    plan(&c, &l);
    return l.total;
}

/* --- Counters --------------------------------------------------------------- */

static void sync_stats(iotc_fwd_t *f)
{
    iotc_pal_t *pal = iotc_module_pal(f->c);

    f->mem->st.local_state = f->mem->leg.state;
    pal_lock(pal);
    f->stats = f->mem->st;
    pal_unlock(pal);
}

/* The current set's counters for a rule's name, or NULL. */
static iotc_fwd_counts_t *rule_counts(iotc_fwd_t *f, iotc_fwd_dir_t dir, const char *name)
{
    struct iotc_fwd_mem *m = f->mem;
    const iotc_fwd_rules_t *r = &m->rules[m->cur];

    for (uint16_t i = 0; i < r->n; i++) {
        if (r->rules[i].dir == dir && strcmp(r->rules[i].name, name) == 0) {
            return &m->counts[m->cur][i];
        }
    }
    return NULL;
}

static void forwarded(iotc_fwd_t *f, iotc_fwd_dir_t dir, const char *rule)
{
    iotc_fwd_counts_t *c = rule_counts(f, dir, rule);

    (dir == IOTC_FWD_UP ? &f->mem->st.up : &f->mem->st.down)->forwarded++;
    if (c != NULL) {
        iotc_pal_t *pal = iotc_module_pal(f->c);

        pal_lock(pal);   /* iotc_fwd_rule_stats() reads them */
        c->forwarded++;
        pal_unlock(pal);
    }
}

static void dropped(iotc_fwd_t *f, iotc_fwd_dir_t dir, iotc_fwd_drop_t why, const char *rule, size_t bytes)
{
    iotc_fwd_counts_t *c = rule != NULL ? rule_counts(f, dir, rule) : NULL;

    (dir == IOTC_FWD_UP ? &f->mem->st.up : &f->mem->st.down)->dropped[why]++;
    if (c != NULL) {
        iotc_pal_t *pal = iotc_module_pal(f->c);

        pal_lock(pal);
        c->dropped[why]++;
        pal_unlock(pal);
    }
    if (IOTC_LOG_ON(IOTC_LOG_DEBUG)) {
        const iotc_log_field_t fl[4] = {
            IOTC_F_NAME(IOTC_KEY_DIR, (uint32_t)dir),
            IOTC_F_NAME(IOTC_KEY_FWD_DROP, (uint32_t)why),
            IOTC_F_STR(IOTC_KEY_RULE, rule != NULL ? rule : ""),
            IOTC_F_U32(IOTC_KEY_BYTES, (uint32_t)bytes),
        };

        iotc_log(f->c, IOTC_LOG_DEBUG, IOTC_LOG_FWD_DROPPED, fl, 4);
    }
}

static void latency(iotc_fwd_t *f, uint32_t ms)
{
    iotc_fwd_stats_t *st = &f->mem->st;
    uint32_t bound = 10;
    size_t i = 0;

    st->latency_last_ms = ms;
    st->latency_max_ms = ms > st->latency_max_ms ? ms : st->latency_max_ms;
    while (i < 5U && ms >= bound) {
        bound *= 10U;
        i++;
    }
    st->latency_hist[i]++;
}

/* --- Rules ---------------------------------------------------------------- */

static bool target_ok(void *ctx, iotc_fwd_dir_t dir, const char *topic, size_t len)
{
    iotc_fwd_t *f = ctx;
    struct iotc_fwd_mem *m = f->mem;
    char buf[IOTC_TOPIC_MAX];

    if (dir == IOTC_FWD_DOWN) {
        return strlen(f->cfg.ns.local_down) + len < f->cfg.max_message;
    }
    if (m->ns_up_len + len > sizeof(buf)) {
        return false;
    }
    memcpy(buf, m->ns_up, m->ns_up_len);
    memcpy(&buf[m->ns_up_len], topic, len);
    return iotc_module_topic_ok(f->c, buf, m->ns_up_len + len, false);
}

/* fwd.rules' cfg_result, of the log's vocabulary (iotc_log_ids.h). */
#define RULES_APPLIED 0U
#define RULES_REFUSED 2U

static void log_rules(iotc_fwd_t *f, const char *version, uint16_t n, bool applied, iotc_fwd_why_t why,
                      const char *rule)
{
    iotc_log_level_t level = applied ? IOTC_LOG_INFO : IOTC_LOG_WARN;

    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t fl[5] = {
            IOTC_F_STR(IOTC_KEY_RULE_SET, version),
            IOTC_F_U32(IOTC_KEY_RULES, n),
            IOTC_F_NAME(IOTC_KEY_CFG_RESULT, applied ? RULES_APPLIED : RULES_REFUSED),
            IOTC_F_NAME(IOTC_KEY_FWD_WHY, (uint32_t)why),
            IOTC_F_STR(IOTC_KEY_RULE, rule != NULL ? rule : ""),
        };

        iotc_log(f->c, level, IOTC_LOG_FWD_RULES, fl, applied ? 3U : (rule != NULL ? 5U : 4U));
    }
}

static iotc_status_t check_into_spare(iotc_fwd_t *f, const iotc_json_t *fwd, iotc_fwd_why_t *why, const char **rule)
{
    struct iotc_fwd_mem *m = f->mem;

    return iotc_fwd_rules_parse(&m->rules[1U - m->cur], fwd, target_ok, f, why, rule);
}

/* The checked set takes over, between two messages (FWD-29); counters
 * follow the names (FWD-30). */
static void swap_rules(iotc_fwd_t *f, const char *version)
{
    struct iotc_fwd_mem *m = f->mem;
    uint8_t next = (uint8_t)(1U - m->cur);
    const iotc_fwd_rules_t *nr = &m->rules[next];
    const iotc_fwd_rules_t *old = &m->rules[m->cur];
    iotc_pal_t *pal = iotc_module_pal(f->c);

    pal_lock(pal);   /* iotc_fwd_rule_stats() reads the set in use */
    for (uint16_t i = 0; i < nr->n; i++) {
        memset(&m->counts[next][i], 0, sizeof(iotc_fwd_counts_t));
        for (uint16_t j = 0; j < old->n; j++) {
            if (old->rules[j].dir == nr->rules[i].dir && strcmp(old->rules[j].name, nr->rules[i].name) == 0) {
                m->counts[next][i] = m->counts[m->cur][j];
            }
        }
    }
    m->cur = next;
    pal_unlock(pal);
    (void)strncpy(m->st.version, version, sizeof(m->st.version) - 1U);
    m->st.version[sizeof(m->st.version) - 1U] = '\0';
    log_rules(f, version, nr->n, true, IOTC_FWD_WHY_INVALID, NULL);
    sync_stats(f);
}

iotc_status_t iotc_fwd_set_rules(iotc_fwd_t *f, const iotc_json_t *fwd, iotc_fwd_why_t *why, const char **rule)
{
    iotc_fwd_why_t w = IOTC_FWD_WHY_INVALID;
    const char *r = NULL;

    if (f == NULL || f->mem == NULL || fwd == NULL) {
        return IOTC_E_ARG;
    }
    if (check_into_spare(f, fwd, &w, &r) != IOTC_OK) {
        log_rules(f, "0", 0, false, w, r);
        if (why != NULL) {
            *why = w;
        }
        if (rule != NULL) {
            *rule = r;
        }
        return IOTC_E_FORMAT;
    }
    swap_rules(f, "0");
    return IOTC_OK;
}

/* --- The reconciled domain (RCN-12) ------------------------------------------ */

static bool recon_check(iotc_fwd_t *f, const uint8_t *content, size_t len)
{
    iotc_fwd_why_t why = IOTC_FWD_WHY_INVALID;
    const char *rule = NULL;
    struct iotc_fwd_mem *m = f->mem;
    iotc_status_t s = iotc_fwd_rules_parse_cbor(&m->rules[1U - m->cur], content, len, target_ok, f, &why, &rule);

    if (s != IOTC_OK) {
        log_rules(f, "", 0, false, why, rule);
    }
    return s == IOTC_OK;
}

static bool recon_valid(void *ctx, uint32_t schema, const uint8_t *content, size_t len)
{
    return schema == 1U && recon_check(ctx, content, len);
}

/* The rule set's version is the content's hash in hex, as the cloud has it
 * (RCN-6), so the diagnostics name the set in use (FWD-30). */
static void recon_apply(void *ctx, const uint8_t *content, size_t len)
{
    iotc_fwd_t *f = ctx;

    if (recon_check(f, content, len)) {
        uint8_t hash[RECON_HASH_BYTES];
        char version[2U * RECON_HASH_BYTES + 1U];

        recon_psa_hash(NULL, content, len, hash);
        for (size_t i = 0; i < sizeof(hash); i++) {
            (void)snprintf(&version[2U * i], 3, "%02x", hash[i]);
        }
        swap_rules(f, version);
    }
}

const iotc_recon_domain_t *iotc_fwd_recon_domain(const iotc_fwd_t *f)
{
    return f != NULL ? &f->recon_domain : NULL;
}

/* --- Up: local to cloud ------------------------------------------------------ */

static uint16_t slots_used(const struct iotc_fwd_mem *m, uint16_t window)
{
    uint16_t n = 0;

    for (uint16_t i = 0; i < window; i++) {
        if (m->slots[i].state != SLOT_FREE) {
            n++;
        }
    }
    return n;
}

/* Slots whose local PUBACK no session wants: they hold the window until
 * the cloud is done with them, so the leg reads only when there are none,
 * as a full window of new messages could come. */
static bool orphans(const iotc_fwd_t *f)
{
    for (uint16_t i = 0; i < f->cfg.window; i++) {
        if (f->mem->slots[i].state != SLOT_FREE && f->mem->slots[i].local_id == 0U) {
            return true;
        }
    }
    return false;
}

static void ack_local(iotc_fwd_t *f, uint16_t id)
{
    struct iotc_fwd_mem *m = f->mem;

    if (iotc_leg_ack(&m->leg, id, m->now) == IOTC_LEG_TX_FULL && m->n_acks < f->cfg.window) {
        m->acks[m->n_acks++] = id;   /* when the send buffer has room */
    }
}

static void flush_acks(iotc_fwd_t *f)
{
    struct iotc_fwd_mem *m = f->mem;
    uint16_t done = 0;

    while (done < m->n_acks && iotc_leg_ack(&m->leg, m->acks[done], m->now) != IOTC_LEG_TX_FULL) {
        done++;
    }
    memmove(m->acks, &m->acks[done], (size_t)(m->n_acks - done) * sizeof(uint16_t));
    m->n_acks = (uint16_t)(m->n_acks - done);
}

/* The cloud is done with a QoS 1 message: acknowledge it locally if this
 * connection delivered it; wait for the broker to send it again if an
 * earlier one did and the session may be kept. */
static void up_done(iotc_fwd_t *f, up_t *s)
{
    if (s->local_id != 0U && !s->local_live) {
        s->state = SLOT_CLOUD_DONE;
        return;
    }
    if (s->local_id != 0U) {
        ack_local(f, s->local_id);
    }
    s->state = SLOT_FREE;
}

static bool cloud_rate_ok(iotc_fwd_t *f)
{
    struct iotc_fwd_mem *m = f->mem;

    if (f->cfg.publish_per_s == 0U) {
        return true;
    }
    if ((uint32_t)(m->now - m->rate_since) >= 1000U) {
        m->rate_since = m->now;
        m->rate_count = 0;
    }
    return m->rate_count < f->cfg.publish_per_s;
}

/* --- Properties (FWD-13) ------------------------------------------------------ */

/* The properties a message keeps: those the other side takes. A content
 * type it can't take, or a payload format other than 0 or 1, is dropped,
 * the message kept, and *dropped counted. NULL: none. */
static const iotc_props_t *keep_props(const iotc_props_t *in, iotc_props_t *out, uint32_t *dropped)
{
    if (in == NULL) {
        return NULL;
    }
    *out = *in;
    if (iotc_module_props_ok(out)) {
        return out;
    }
    (*dropped)++;
    out->content_type = NULL;
    out->content_type_len = 0;
    out->payload_format = out->payload_format <= 1U ? out->payload_format : 0U;
    return out;
}

/* What is left of a message expiry after waiting since t0, in *left (0:
 * none); false if it ran out. A whole second not yet over still counts, as
 * MQTT's servers count it (MQTT 5, 3.3.2.3.3). */
static bool expiry_left(uint32_t expiry_s, uint32_t t0, uint32_t now, uint32_t *left)
{
    uint32_t waited_ms = now - t0;

    *left = 0;
    if (expiry_s == 0U) {
        return true;
    }
    if ((uint64_t)waited_ms >= (uint64_t)expiry_s * 1000U) {
        return false;
    }
    *left = expiry_s - waited_ms / 1000U;
    return true;
}

/* IOTC_OK, or why it can't go now in *cause; IOTC_E_ARG or
 * IOTC_E_TOO_LARGE if it never can. IOTC_E_TOO_LARGE with *limit set
 * when it fits the profile and the client but not this server: the
 * server's word, which may change on the next connection. */
static iotc_status_t publish_up(iotc_fwd_t *f, up_t *s, iotc_fwd_stall_t *cause, uint32_t *limit)
{
    iotc_msg_t msg;
    iotc_props_t *props = &s->props;
    iotc_conn_info_t info;
    iotc_status_t st;

    if (iotc_state(f->c) != IOTC_CONNECTED) {
        *cause = IOTC_FWD_STALL_DISCONNECTED;
        return IOTC_E_STATE;
    }
    iotc_module_conn_info(f->c, &info);
    if (s->qos == 1U && info.server_max_qos == 0U) {
        /* The cloud takes no QoS 1 on this connection: it waits, held by the
         * local broker too, for a connection that does. Sent at QoS 0 it
         * would lose its guarantee; failed, it would be tried at once. */
        *cause = IOTC_FWD_STALL_QOS;
        return IOTC_E_FULL;
    }
    if (!cloud_rate_ok(f)) {
        *cause = IOTC_FWD_STALL_RATE;
        f->mem->rate_again = f->mem->rate_since + 1000U;
        return IOTC_E_FULL;
    }
    memset(&msg, 0, sizeof(msg));
    msg.topic = s->topic;
    msg.topic_len = s->topic_len;
    msg.payload = s->payload;
    msg.payload_len = s->payload_len;
    msg.qos = s->qos;
    msg.retain = s->retain;   /* FWD-12; never on a cloud that keeps none (retain_lost()) */
    (void)expiry_left(s->expiry_s, s->t0, f->mem->now, &props->expiry_s);   /* the caller dropped it if run out */
    if (props->content_type != NULL || props->payload_format != 0U || props->expiry_s != 0U) {
        msg.props = props;
    }
    st = iotc_publish(f->c, &msg, &s->id);
    if (st == IOTC_OK) {
        f->mem->rate_count++;
        f->mem->queued = true;
    }
    if (st == IOTC_E_RATE) {   /* the device's own limit (MQTT-12) */
        f->mem->rate_again = f->mem->now + iotc_module_limit_wait(f->c);
    }
    *limit = 0;
    if (st == IOTC_E_TOO_LARGE) {
        (void)iotc_module_over_server(f->c, &msg, limit);
    }
    *cause = st == IOTC_E_GATED ? IOTC_FWD_STALL_GATED
             : st == IOTC_E_STATE ? IOTC_FWD_STALL_DISCONNECTED
             : st == IOTC_E_RATE  ? IOTC_FWD_STALL_RATE
                                  : IOTC_FWD_STALL_SLOTS_FULL;
    return st;
}

/* A stall begins, or goes on with this cause. Its time is kept by cause:
 * one that changes cause, such as a cloud that takes no QoS 1 and then a
 * lost connection, would otherwise all count as its last
 * (cloud-interop.md, question 5). */
static void stall_begin(iotc_fwd_t *f, iotc_fwd_stall_t cause)
{
    struct iotc_fwd_mem *m = f->mem;

    if (!m->stalled) {
        m->stalled = true;
        m->stall_since = m->now;
        m->stall_first = cause;
        memset(m->stall_ms, 0, sizeof(m->stall_ms));
    } else if (cause == m->stall_cause) {
        return;
    } else {
        m->stall_ms[m->stall_cause] += m->now - m->cause_since;
    }
    m->stall_cause = cause;
    m->cause_since = m->now;
}

/* Counted, and said, by the cause that began it, with the one it ended
 * under; each cause's time goes to its own stalled_ms. */
static void stall_end(iotc_fwd_t *f)
{
    struct iotc_fwd_mem *m = f->mem;
    uint32_t ms = m->now - m->stall_since;

    if (!m->stalled) {
        return;
    }
    m->stalled = false;
    if (ms < f->cfg.stall_report_ms) {
        return;
    }
    m->stall_ms[m->stall_cause] += m->now - m->cause_since;
    m->st.stalls[m->stall_first]++;
    for (size_t i = 0; i < IOTC_FWD_STALLS; i++) {
        m->st.stalled_ms[i] += m->stall_ms[i];
    }
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t fl[4] = {
            IOTC_F_NAME(IOTC_KEY_CAUSE, (uint32_t)m->stall_first),
            IOTC_F_U32(IOTC_KEY_MS, ms),
            IOTC_F_U32(IOTC_KEY_HELD, slots_used(m, f->cfg.window)),
            IOTC_F_NAME(IOTC_KEY_LAST_CAUSE, (uint32_t)m->stall_cause),
        };

        iotc_log(f->c, IOTC_LOG_INFO, IOTC_LOG_FWD_STALL, fl, 4);
    }
}

/* Said once a connection, for the first message of its kind. */
static void said_once(iotc_fwd_t *f, bool *said, iotc_log_level_t level, iotc_log_id_t id, const up_t *s,
                      uint32_t limit)
{
    if (*said) {
        return;
    }
    *said = true;
    if (IOTC_LOG_ON(level)) {
        const iotc_log_field_t fl[3] = {
            IOTC_F_STR(IOTC_KEY_RULE, s->rule),
            IOTC_F_U32(IOTC_KEY_BYTES, (uint32_t)s->payload_len),
            IOTC_F_U32(IOTC_KEY_LIMIT, limit),
        };

        iotc_log(f->c, level, id, fl, 3);
    }
}

/* A message set aside for this connection, run out while it waited:
 * dropped as any other that expires. */
static void expire_set_aside(iotc_fwd_t *f)
{
    struct iotc_fwd_mem *m = f->mem;
    uint32_t left;

    for (uint16_t i = 0; i < f->cfg.window; i++) {
        up_t *u = &m->slots[i];
        if (u->state == SLOT_WAITING && u->set_aside && !expiry_left(u->expiry_s, u->t0, m->now, &left)) {
            dropped(f, IOTC_FWD_UP, IOTC_FWD_DROP_EXPIRED, u->rule, u->payload_len);
            up_done(f, u);
            m->queued = true;   /* step again now: its local PUBACK is to go */
        }
    }
}

/* A retained message, and this connection's cloud keeps none (Retain
 * Available 0). Sent without its flag, it would leave the cloud's older
 * retained message on its topic as the topic's value, for every new
 * subscriber, until the next retained one: a server in an attacker's
 * hands could freeze them so (cloud-interop.md, question 4). */
static bool retain_lost(const iotc_fwd_t *f, const up_t *s)
{
    iotc_conn_info_t info;

    if (!s->retain || iotc_state(f->c) != IOTC_CONNECTED) {
        return false;
    }
    iotc_module_conn_info(f->c, &info);
    return !info.server_retain;
}

/* A QoS 1 message older than self (any, if self is NULL) waits for this
 * cloud topic. Nothing overtakes it there: a consumer that takes the
 * latest to arrive as the current value, or a retained message, would
 * get the older one last (cloud-interop.md, question 3). */
static bool older_waits(const iotc_fwd_t *f, const char *topic, size_t len, const up_t *self)
{
    for (uint16_t i = 0; i < f->cfg.window; i++) {
        const up_t *u = &f->mem->slots[i];
        if (u != self && u->state == SLOT_WAITING && u->topic_len == len && memcmp(u->topic, topic, len) == 0 &&
            (self == NULL || (int32_t)(u->seq - self->seq) < 0)) {
            return true;
        }
    }
    return false;
}

/* Publish the waiting slots, oldest first, until one can't go. One over
 * this server's Maximum Packet Size, but within the profile's, waits for
 * the next connection while later ones on other topics pass it; those on
 * its own topic wait behind it (question 3). The limit is the
 * server's word, which a server in an attacker's hands, or one set up
 * wrong, may give. Dropped, and acknowledged to the local broker, it
 * would be lost for good (cloud-interop.md, question 2). A retained one,
 * on a connection that keeps none, waits so too (question 4). */
static void publish_waiting(iotc_fwd_t *f)
{
    struct iotc_fwd_mem *m = f->mem;

    expire_set_aside(f);
    for (;;) {
        up_t *next = NULL;
        iotc_fwd_stall_t cause = IOTC_FWD_STALL_SLOTS_FULL;
        iotc_status_t s;
        uint32_t left;
        uint32_t limit;

        for (uint16_t i = 0; i < f->cfg.window; i++) {
            up_t *u = &m->slots[i];
            if (u->state == SLOT_WAITING && !u->set_aside && (next == NULL || (int32_t)(u->seq - next->seq) < 0) &&
                !older_waits(f, u->topic, u->topic_len, u)) {
                next = u;
            }
        }
        if (next == NULL) {
            return;
        }
        if (!expiry_left(next->expiry_s, next->t0, m->now, &left)) {
            dropped(f, IOTC_FWD_UP, IOTC_FWD_DROP_EXPIRED, next->rule, next->payload_len);
            up_done(f, next);
            m->queued = true;   /* step again now: its local PUBACK is to go */
            continue;
        }
        if (retain_lost(f, next)) {
            next->set_aside = true;
            m->st.no_retain++;   /* fwd.cloud_limits said it, once a connection */
            continue;
        }
        s = publish_up(f, next, &cause, &limit);
        if (s == IOTC_OK) {
            next->state = SLOT_IN_CLOUD;
            continue;
        }
        if (s == IOTC_E_TOO_LARGE && limit != 0U) {
            next->set_aside = true;
            m->st.over_server++;
            said_once(f, &m->over_server_said, IOTC_LOG_WARN, IOTC_LOG_FWD_OVER_SERVER, next, limit);
            continue;
        }
        if (s == IOTC_E_TOO_LARGE) {
            /* Over the profile's limit or the client's buffer: no connection
             * takes it. Said at error level, as it means a sender that
             * doesn't know the product's limit. */
            said_once(f, &m->too_large_said, IOTC_LOG_ERROR, IOTC_LOG_FWD_TOO_LARGE, next, 0);
        }
        if (s == IOTC_E_TOO_LARGE || s == IOTC_E_ARG) {
            dropped(f, IOTC_FWD_UP, s == IOTC_E_ARG ? IOTC_FWD_DROP_BAD_TARGET : IOTC_FWD_DROP_TOO_LARGE, next->rule,
                    next->payload_len);
            up_done(f, next);
            m->queued = true;   /* step again now: its local PUBACK is to go */
            continue;
        }
        stall_begin(f, cause);
        return;
    }
}

/* The window: its fill, and the stall it means when full (FWD-15). */
static void window_watch(iotc_fwd_t *f)
{
    struct iotc_fwd_mem *m = f->mem;
    uint16_t used = slots_used(m, f->cfg.window);
    bool full = used >= f->cfg.window;
    bool waiting = false;

    m->st.window_peak = used > m->st.window_peak ? used : m->st.window_peak;
    if (full && !m->window_was_full) {
        m->window_full_since = m->now;
    }
    if (m->q0_hold && (int32_t)(m->now - m->q0_hold_until) >= 0) {
        m->q0_hold = false;   /* now: after 24.9 days, half the clock, the time would be ahead again */
    }
    if (!full && m->window_was_full) {
        m->st.window_full_ms += m->now - m->window_full_since;
        m->q0_hold = true;
        m->q0_hold_until = m->now + m->st.latency_last_ms;   /* a round trip more (FWD-16) */
    }
    m->window_was_full = full;
    for (uint16_t i = 0; i < f->cfg.window && !waiting; i++) {
        waiting = m->slots[i].state == SLOT_WAITING;
    }
    if (full && !waiting) {
        stall_begin(f, IOTC_FWD_STALL_SLOTS_FULL);
    } else if (!full && !waiting) {
        stall_end(f);
    }
}

static bool qos0_may_go(const iotc_fwd_t *f)
{
    const struct iotc_fwd_mem *m = f->mem;

    /* A cloud that takes no QoS 1 still takes QoS 0: that stall holds QoS 1
     * only, and QoS 0 goes past it. */
    return (!m->stalled || m->stall_cause == IOTC_FWD_STALL_QOS) && !m->window_was_full &&
           (!m->q0_hold || (int32_t)(m->now - m->q0_hold_until) >= 0) && iotc_state(f->c) == IOTC_CONNECTED;
}

static void up_message(void *ctx, const iotc_leg_msg_t *lm)
{
    iotc_fwd_t *f = ctx;
    struct iotc_fwd_mem *m = f->mem;
    size_t ns_len = strlen(f->cfg.ns.local_up);
    const iotc_fwd_rule_t *rule;
    const iotc_props_t *props;
    iotc_props_t kept;
    up_t *s = NULL;
    iotc_fwd_stall_t cause;
    uint32_t limit;
    size_t n = 0;

    /* A QoS 1 message sent again after a reconnect that kept the session:
     * it has its slot already. */
    for (uint16_t i = 0; lm->qos == 1U && i < f->cfg.window; i++) {
        up_t *u = &m->slots[i];
        if (u->state != SLOT_FREE && u->local_id == lm->packet_id && !u->local_live) {
            u->local_live = true;
            if (u->state == SLOT_CLOUD_DONE) {
                up_done(f, u);
            }
            return;
        }
    }
    rule = starts(lm->topic, lm->topic_len, f->cfg.ns.local_up, ns_len)
               ? iotc_fwd_rules_match(&m->rules[m->cur], IOTC_FWD_UP, &lm->topic[ns_len], lm->topic_len - ns_len)
               : NULL;
    if (rule == NULL) {
        dropped(f, IOTC_FWD_UP, IOTC_FWD_DROP_NO_RULE, NULL, lm->payload_len);
        goto done;
    }
    if ((size_t)lm->topic_len + lm->payload_len > f->cfg.max_message) {
        dropped(f, IOTC_FWD_UP, IOTC_FWD_DROP_TOO_LARGE, rule->name, lm->payload_len);
        goto done;
    }
    if (lm->qos == 1U) {
        for (uint16_t i = 0; i < f->cfg.window && s == NULL; i++) {
            s = m->slots[i].state == SLOT_FREE ? &m->slots[i] : NULL;
        }
    } else if (qos0_may_go(f)) {
        for (size_t i = 0; i < QOS0_BUFFERS && s == NULL; i++) {
            s = m->q0[i].state == SLOT_FREE ? &m->q0[i] : NULL;
        }
    }
    if (s == NULL && lm->qos == 1U) {
        /* The broker sent more than the window (FWD-15): it keeps the
         * message, and sends it again on the next connection. */
        m->overrun = true;
        return;
    }
    if (s == NULL) {
        /* QoS 0 in a stall, or its pool full. */
        dropped(f, IOTC_FWD_UP, IOTC_FWD_DROP_QOS0_STALL, rule->name, lm->payload_len);
        goto done;
    }
    if (iotc_fwd_rules_target(rule, m->ns_up, m->ns_up_len, &lm->topic[ns_len], lm->topic_len - ns_len, s->topic,
                              sizeof(s->topic), &n) != IOTC_OK ||
        !iotc_module_topic_ok(f->c, s->topic, n, false)) {
        dropped(f, IOTC_FWD_UP, IOTC_FWD_DROP_BAD_TARGET, rule->name, lm->payload_len);
        goto done;
    }
    if (lm->qos == 0U && older_waits(f, s->topic, n, NULL)) {
        /* QoS 1 waits on its topic: QoS 0 can't go past it, nor wait
         * (FWD-16). */
        dropped(f, IOTC_FWD_UP, IOTC_FWD_DROP_QOS0_STALL, rule->name, lm->payload_len);
        goto done;
    }
    s->topic_len = (uint16_t)n;
    memcpy(s->payload, lm->payload, lm->payload_len);
    s->payload_len = lm->payload_len;
    s->qos = lm->qos;
    s->retain = rule->retain && lm->retain;   /* FWD-12 */
    s->local_id = lm->packet_id;
    s->local_live = true;
    s->seq = m->seq++;
    s->t0 = m->now;
    props = keep_props(lm->props, &kept, &m->st.up_props_dropped);
    memset(&s->props, 0, sizeof(s->props));
    s->expiry_s = props != NULL ? props->expiry_s : 0U;
    if (props != NULL) {
        s->props.payload_format = props->payload_format;
        if (props->content_type != NULL) {
            memcpy(s->content_type, props->content_type, props->content_type_len);   /* at most IOTC_CONTENT_TYPE_MAX */
            s->props.content_type = s->content_type;
            s->props.content_type_len = props->content_type_len;
        }
    }
    memcpy(s->rule, rule->name, strlen(rule->name) + 1U);   /* at most IOTC_FWD_NAME_MAX */
    s->set_aside = false;
    if (s->qos == 1U) {
        s->state = SLOT_WAITING;
        publish_waiting(f);
        return;
    }
    s->state = SLOT_IN_CLOUD;
    if (retain_lost(f, s) || publish_up(f, s, &cause, &limit) != IOTC_OK) {   /* QoS 0 can't wait (FWD-16) */
        s->state = SLOT_FREE;
        dropped(f, IOTC_FWD_UP, IOTC_FWD_DROP_QOS0_STALL, rule->name, lm->payload_len);
    }
    return;
done:
    if (lm->qos == 1U) {
        ack_local(f, lm->packet_id);   /* dropped for good: the broker needn't keep it */
    }
}

static void up_published(iotc_fwd_t *f, const iotc_event_t *e)
{
    struct iotc_fwd_mem *m = f->mem;

    for (uint16_t i = 0; i < f->cfg.window + QOS0_BUFFERS; i++) {
        up_t *s = i < f->cfg.window ? &m->slots[i] : &m->q0[i - f->cfg.window];

        if (s->state != SLOT_IN_CLOUD || s->id != e->u.published.id) {
            continue;
        }
        switch (e->u.published.result) {
        case IOTC_PUB_SENT:
        case IOTC_PUB_ACKNOWLEDGED:
            forwarded(f, IOTC_FWD_UP, s->rule);
            latency(f, m->now - s->t0);
            break;
        case IOTC_PUB_REFUSED:
            dropped(f, IOTC_FWD_UP, IOTC_FWD_DROP_REFUSED, s->rule, s->payload_len);
            break;
        case IOTC_PUB_EXPIRED:   /* ran out in the client's queue */
            dropped(f, IOTC_FWD_UP, IOTC_FWD_DROP_EXPIRED, s->rule, s->payload_len);
            break;
        default:   /* failed */
            if (s->qos == 1U) {
                s->state = SLOT_WAITING;   /* again when the connection is back */
                return;
            }
            dropped(f, IOTC_FWD_UP, IOTC_FWD_DROP_QOS0_STALL, s->rule, s->payload_len);
            break;
        }
        if (s->qos == 1U) {
            up_done(f, s);
        } else {
            s->state = SLOT_FREE;
        }
        return;
    }
}

/* --- Down: cloud to local ---------------------------------------------------- */

static void down_hdr(const struct iotc_fwd_mem *m, size_t at, down_hdr_t *h)
{
    memcpy(h, &m->down[at], sizeof(*h));
}

static void down_put_hdr(struct iotc_fwd_mem *m, size_t at, const down_hdr_t *h)
{
    memcpy(&m->down[at], h, sizeof(*h));
}

static void down_kill(struct iotc_fwd_mem *m, size_t at, down_hdr_t *h)
{
    h->state = DOWN_DEAD;
    down_put_hdr(m, at, h);
    m->down_live -= h->size;
}

/* Move the live entries to the front, in order. */
static void down_compact(struct iotc_fwd_mem *m)
{
    size_t to = 0;

    for (size_t at = 0; at < m->down_end;) {
        down_hdr_t h;

        down_hdr(m, at, &h);
        if (h.state != DOWN_DEAD) {
            memmove(&m->down[to], &m->down[at], h.size);
            to += h.size;
        }
        at += h.size;
    }
    m->down_end = to;
}

/* Drop the oldest unsent entry of a QoS (FWD-17); false if none. */
static bool down_drop_oldest(iotc_fwd_t *f, uint8_t qos)
{
    struct iotc_fwd_mem *m = f->mem;

    for (size_t at = 0; at < m->down_end;) {
        down_hdr_t h;

        down_hdr(m, at, &h);
        if (h.state == DOWN_UNSENT && h.qos == qos) {
            dropped(f, IOTC_FWD_DOWN, IOTC_FWD_DROP_BUFFER_FULL, h.rule, h.payload_len);
            down_kill(m, at, &h);
            return true;
        }
        at += h.size;
    }
    return false;
}

/* Room for need bytes at the end: compacting, then dropping QoS 0 first,
 * then the oldest QoS 1 not yet sent (FWD-17). */
static bool down_room(iotc_fwd_t *f, size_t need, uint8_t qos)
{
    struct iotc_fwd_mem *m = f->mem;

    for (;;) {
        if (f->cfg.down_buffer - m->down_end >= need) {
            return true;
        }
        if (m->down_live < m->down_end) {
            down_compact(m);
            continue;
        }
        if (!down_drop_oldest(f, 0) && (qos == 0U || !down_drop_oldest(f, 1))) {
            return false;
        }
    }
}

static void down_message(void *ctx, const iotc_rx_msg_t *rm)
{
    iotc_fwd_t *f = ctx;
    struct iotc_fwd_mem *m = f->mem;
    const char *topic = (const char *)rm->topic;
    const iotc_fwd_rule_t *rule;
    const iotc_props_t *props;
    iotc_props_t kept;
    size_t ns_len = strlen(f->cfg.ns.local_down);
    size_t n = 0;
    down_hdr_t h;

    rule = starts(topic, rm->topic_len, m->ns_down, m->ns_down_len)
               ? iotc_fwd_rules_match(&m->rules[m->cur], IOTC_FWD_DOWN, &topic[m->ns_down_len],
                                      rm->topic_len - m->ns_down_len)
               : NULL;
    if (rule == NULL) {
        dropped(f, IOTC_FWD_DOWN, IOTC_FWD_DROP_NO_RULE, NULL, rm->payload_len);
        return;
    }
    if (iotc_fwd_rules_target(rule, f->cfg.ns.local_down, ns_len, &topic[m->ns_down_len],
                              rm->topic_len - m->ns_down_len, m->scratch, f->cfg.max_message, &n) != IOTC_OK ||
        n + rm->payload_len > f->cfg.max_message) {
        dropped(f, IOTC_FWD_DOWN, IOTC_FWD_DROP_TOO_LARGE, rule->name, rm->payload_len);
        return;
    }
    props = keep_props(rm->props, &kept, &m->st.down_props_dropped);
    memset(&h, 0, sizeof(h));
    h.expiry_s = props != NULL ? props->expiry_s : 0U;
    h.t0 = m->now;
    h.payload_format = props != NULL ? props->payload_format : 0U;
    h.has_ct = props != NULL && props->content_type != NULL;
    h.ct_len = h.has_ct ? props->content_type_len : 0U;
    h.size = (uint32_t)(sizeof(h) + n + rm->payload_len + h.ct_len);
    h.payload_len = (uint32_t)rm->payload_len;
    h.topic_len = (uint16_t)n;
    h.qos = rm->qos >= 1U ? 1U : 0U;
    h.retain = rule->retain && rm->retain;   /* FWD-12 */
    h.state = DOWN_UNSENT;
    memcpy(h.rule, rule->name, strlen(rule->name) + 1U);
    if (!down_room(f, h.size, h.qos)) {
        dropped(f, IOTC_FWD_DOWN, IOTC_FWD_DROP_BUFFER_FULL, rule->name, rm->payload_len);
        return;
    }
    down_put_hdr(m, m->down_end, &h);
    memcpy(&m->down[m->down_end + sizeof(h)], m->scratch, n);
    memcpy(&m->down[m->down_end + sizeof(h) + n], rm->payload, rm->payload_len);
    if (h.has_ct) {
        memcpy(&m->down[m->down_end + sizeof(h) + n + rm->payload_len], props->content_type, h.ct_len);
    }
    m->down_end += h.size;
    m->down_live += h.size;
    m->st.down_buffer_peak = m->down_live > m->st.down_buffer_peak ? (uint32_t)m->down_live : m->st.down_buffer_peak;
}

/* Send what the local broker can take, in order: first QoS 1 messages in
 * flight before a reconnect that kept the session, then new ones. */
static void down_send(iotc_fwd_t *f)
{
    struct iotc_fwd_mem *m = f->mem;

    if (m->leg.state != IOTC_FWD_LOCAL_READY) {
        return;
    }
    for (size_t at = 0; at < m->down_end;) {
        down_hdr_t h;
        iotc_leg_msg_t lm;
        iotc_props_t props;
        iotc_leg_status_t s;
        uint16_t id = 0;
        size_t here = at;

        down_hdr(m, at, &h);
        at += h.size;
        if (h.state == DOWN_DEAD || (h.state == DOWN_IN_FLIGHT && h.sent_here)) {
            continue;
        }
        memset(&props, 0, sizeof(props));
        if (!expiry_left(h.expiry_s, h.t0, m->now, &props.expiry_s)) {
            if (h.state == DOWN_UNSENT) {
                dropped(f, IOTC_FWD_DOWN, IOTC_FWD_DROP_EXPIRED, h.rule, h.payload_len);
                down_kill(m, here, &h);
                continue;
            }
            props.expiry_s = 1;   /* in flight: the broker has it, and its session expects it again */
        }
        props.content_type = h.has_ct ? (const char *)&m->down[here + sizeof(h) + h.topic_len + h.payload_len] : NULL;
        props.content_type_len = h.ct_len;
        props.payload_format = h.payload_format;
        memset(&lm, 0, sizeof(lm));
        lm.topic = (const char *)&m->down[here + sizeof(h)];
        lm.topic_len = h.topic_len;
        lm.payload = &m->down[here + sizeof(h) + h.topic_len];
        lm.payload_len = h.payload_len;
        lm.qos = h.qos;
        lm.retain = h.retain;
        lm.packet_id = h.state == DOWN_IN_FLIGHT ? h.packet_id : 0U;
        lm.props = h.has_ct || h.payload_format != 0U || props.expiry_s != 0U ? &props : NULL;
        s = iotc_leg_publish(&m->leg, &lm, &id, m->now);
        if (s == IOTC_LEG_OK) {
            if (h.qos == 0U) {
                forwarded(f, IOTC_FWD_DOWN, h.rule);
                down_kill(m, here, &h);
            } else {
                h.state = DOWN_IN_FLIGHT;
                h.packet_id = id;
                h.sent_here = true;
                down_put_hdr(m, here, &h);
            }
            continue;
        }
        if (s == IOTC_LEG_TOO_LARGE || s == IOTC_LEG_NO_RETAIN || s == IOTC_LEG_ARG) {
            dropped(f, IOTC_FWD_DOWN, s == IOTC_LEG_TOO_LARGE ? IOTC_FWD_DROP_TOO_LARGE : IOTC_FWD_DROP_REFUSED, h.rule,
                    h.payload_len);
            down_kill(m, here, &h);
            continue;
        }
        return;   /* full, or no room to send: the next step */
    }
    if (m->down_live == 0U) {
        m->down_end = 0;
    }
}

static void down_puback(void *ctx, uint16_t packet_id, uint8_t reason)
{
    iotc_fwd_t *f = ctx;
    struct iotc_fwd_mem *m = f->mem;

    for (size_t at = 0; at < m->down_end;) {
        down_hdr_t h;

        down_hdr(m, at, &h);
        if (h.state == DOWN_IN_FLIGHT && h.packet_id == packet_id) {
            if (reason >= 0x80U) {
                dropped(f, IOTC_FWD_DOWN, IOTC_FWD_DROP_REFUSED, h.rule, h.payload_len);
            } else {
                forwarded(f, IOTC_FWD_DOWN, h.rule);
            }
            down_kill(m, at, &h);
            return;
        }
        at += h.size;
    }
}

/* --- The local connection ----------------------------------------------------- */

/* fwd.local: a state entered, or an end, why given. An end before the
 * leg began (the socket wouldn't open) is logged only when its why is
 * new, so a broker that is down doesn't fill the log. */
static void log_local(iotc_fwd_t *f, iotc_fwd_local_why_t why, bool began)
{
    struct iotc_fwd_mem *m = f->mem;
    iotc_fwd_local_state_t state = m->leg.state;
    bool ready = state == IOTC_FWD_LOCAL_READY;

    if (why == IOTC_FWD_LOCAL_WHY_NONE && state == m->logged_state) {
        return;
    }
    if (why != IOTC_FWD_LOCAL_WHY_NONE && !began && why == m->last_why) {
        return;
    }
    m->logged_state = state;
    m->last_why = why != IOTC_FWD_LOCAL_WHY_NONE ? why : m->last_why;
    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t fl[3] = {
            IOTC_F_NAME(IOTC_KEY_LOCAL_STATE, (uint32_t)state),
            IOTC_F_NAME(IOTC_KEY_LOCAL_WHY, (uint32_t)why),
            IOTC_F_BOOL(IOTC_KEY_SESSION_PRESENT, m->session_present),
        };

        iotc_log(f->c, why != IOTC_FWD_LOCAL_WHY_NONE ? IOTC_LOG_WARN : IOTC_LOG_INFO, IOTC_LOG_FWD_LOCAL, fl,
                 ready ? 3U : 2U);
    }
}

static void local_session(void *ctx, bool session_present)
{
    iotc_fwd_t *f = ctx;
    struct iotc_fwd_mem *m = f->mem;

    m->session_present = session_present;
    if (!session_present) {
        /* The broker forgot both directions: up, no PUBACK is wanted for
         * what the window holds; down, what was in flight goes again as new. */
        for (uint16_t i = 0; i < f->cfg.window; i++) {
            up_t *s = &m->slots[i];
            s->local_id = 0;
            if (s->state == SLOT_CLOUD_DONE) {
                s->state = SLOT_FREE;
            }
        }
        for (size_t at = 0; at < m->down_end;) {
            down_hdr_t h;

            down_hdr(m, at, &h);
            if (h.state == DOWN_IN_FLIGHT) {
                h.state = DOWN_UNSENT;
                h.packet_id = 0;
                down_put_hdr(m, at, &h);
            }
            at += h.size;
        }
        if (m->had_session) {
            m->st.local_sessions_lost++;
            if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
                iotc_log(f->c, IOTC_LOG_WARN, IOTC_LOG_FWD_SESSION_LOST, NULL, 0);
            }
        }
    }
    m->had_session = true;
    m->st.local_connects++;
}

/* The connection is over: forget what was on it. */
static void local_closed(iotc_fwd_t *f, iotc_fwd_local_why_t why)
{
    struct iotc_fwd_mem *m = f->mem;
    bool began = m->link == LINK_UP;

    if (m->leg.state != IOTC_FWD_LOCAL_IDLE) {
        iotc_leg_close(&m->leg, why);
    }
    if (m->t != NULL && m->link != LINK_DOWN) {
        m->t->close(m->t->ctx);
        m->t->watch(m->t->ctx, 0);
    }
    m->link = LINK_DOWN;
    m->link_at = m->now + m->backoff_ms;
    m->backoff_ms = m->backoff_ms * 2U > BACKOFF_MAX_MS ? BACKOFF_MAX_MS : m->backoff_ms * 2U;
    m->n_acks = 0;
    m->overrun = false;
    m->session_present = false;
    for (uint16_t i = 0; i < f->cfg.window; i++) {
        m->slots[i].local_live = false;
    }
    for (size_t at = 0; at < m->down_end;) {
        down_hdr_t h;

        down_hdr(m, at, &h);
        if (h.sent_here) {
            h.sent_here = false;
            down_put_hdr(m, at, &h);
        }
        at += h.size;
    }
    log_local(f, why, began);
}

static void local_opened(iotc_fwd_t *f)
{
    struct iotc_fwd_mem *m = f->mem;

    m->link = LINK_UP;
    if (iotc_leg_open(&m->leg, m->now) != IOTC_LEG_OK) {
        local_closed(f, IOTC_FWD_LOCAL_WHY_PROTOCOL);
        return;
    }
    log_local(f, IOTC_FWD_LOCAL_WHY_NONE, true);
}

/* Send what the leg has: false if the connection ended. */
static bool local_send(iotc_fwd_t *f)
{
    struct iotc_fwd_mem *m = f->mem;
    size_t len;
    const uint8_t *p = iotc_leg_tx(&m->leg, &len);

    while (len != 0U) {
        int r = m->t->send(m->t->ctx, p, len);

        if (r == IOTC_PAL_WOULD_BLOCK) {
            return true;
        }
        if (r <= 0) {
            local_closed(f, r == IOTC_PAL_CLOSED ? IOTC_FWD_LOCAL_WHY_CLOSED : IOTC_FWD_LOCAL_WHY_SOCKET);
            return false;
        }
        iotc_leg_sent(&m->leg, (size_t)r);
        p = iotc_leg_tx(&m->leg, &len);
    }
    return true;
}

/* One read: false if the connection ended. */
static bool local_read(iotc_fwd_t *f)
{
    struct iotc_fwd_mem *m = f->mem;
    size_t room;
    uint8_t *p = iotc_leg_rx_space(&m->leg, &room);
    int r;

    if (orphans(f) || room == 0U) {
        return true;
    }
    r = m->t->recv(m->t->ctx, p, room < LOCAL_READ_MAX ? room : LOCAL_READ_MAX);
    if (r == IOTC_PAL_WOULD_BLOCK) {
        return true;
    }
    if (r <= 0) {
        local_closed(f, r == IOTC_PAL_CLOSED ? IOTC_FWD_LOCAL_WHY_CLOSED : IOTC_FWD_LOCAL_WHY_SOCKET);
        return false;
    }
    if (iotc_leg_received(&m->leg, (size_t)r, m->now) == IOTC_LEG_ENDED) {
        local_closed(f, m->leg.why);
        return false;
    }
    if (m->overrun) {
        local_closed(f, IOTC_FWD_LOCAL_WHY_OVERRUN);
        return false;
    }
    if (m->leg.state == IOTC_FWD_LOCAL_READY) {
        m->backoff_ms = BACKOFF_MIN_MS;
    }
    log_local(f, IOTC_FWD_LOCAL_WHY_NONE, true);
    return true;
}

/* The local connection's step; its next deadline. */
static uint32_t local_step(iotc_fwd_t *f)
{
    struct iotc_fwd_mem *m = f->mem;
    uint32_t next = m->now + 1000U;
    size_t pending;
    int r;

    if (m->t == NULL) {
        return next;
    }
    if (m->link == LINK_DOWN) {
        if ((int32_t)(m->now - m->link_at) < 0) {
            return m->link_at;
        }
        r = m->t->open(m->t->ctx);
        if (r == 0) {
            local_opened(f);
        } else if (r == IOTC_PAL_PENDING) {
            m->link = LINK_OPENING;
            m->link_at = m->now;
            m->t->watch(m->t->ctx, IOTC_WAIT_WRITE);
            return m->now + OPEN_TIMEOUT_MS;
        } else {
            local_closed(f, IOTC_FWD_LOCAL_WHY_SOCKET);
            return m->link_at;
        }
    }
    if (m->link == LINK_OPENING) {
        r = m->t->connected(m->t->ctx);
        if (r == IOTC_PAL_PENDING && (uint32_t)(m->now - m->link_at) < OPEN_TIMEOUT_MS) {
            return m->link_at + OPEN_TIMEOUT_MS;
        }
        if (r != 0) {
            local_closed(f, r == IOTC_PAL_PENDING ? IOTC_FWD_LOCAL_WHY_TIMEOUT : IOTC_FWD_LOCAL_WHY_SOCKET);
            return m->link_at;
        }
        local_opened(f);
    }
    if (m->link != LINK_UP || !local_send(f) || !local_read(f)) {
        return m->link_at;
    }
    flush_acks(f);
    down_send(f);
    if (iotc_leg_tick(&m->leg, m->now, &next) == IOTC_LEG_ENDED) {
        local_closed(f, m->leg.why);
        return m->link_at;
    }
    if (!local_send(f)) {
        return m->link_at;
    }
    (void)iotc_leg_tx(&m->leg, &pending);
    m->t->watch(m->t->ctx, (orphans(f) ? 0U : IOTC_WAIT_READ) | (pending != 0U ? IOTC_WAIT_WRITE : 0U));
    return next;
}

/* --- The module's hooks ------------------------------------------------------- */

/* The down subscription, as registration's: IOTC_E_STATE means held
 * already, or on its way, after a lost session too (MQTT-6). */
static void subscribe_down(iotc_fwd_t *f)
{
    f->mem->subscribe = iotc_subscribe(f->c, &f->sub_down) == IOTC_E_FULL;
}

static void on_connected(iotc_module_t *mod, bool session_present)
{
    iotc_fwd_t *f = (iotc_fwd_t *)mod;
    struct iotc_fwd_mem *m = f->mem;

    (void)session_present;
    m->over_server_said = false;
    m->too_large_said = false;
    for (uint16_t i = 0; i < f->cfg.window; i++) {
        m->slots[i].set_aside = false;   /* a new server, or the same with new limits */
    }
    subscribe_down(f);
}

static uint32_t on_step(iotc_module_t *mod, uint32_t now_ms)
{
    iotc_fwd_t *f = (iotc_fwd_t *)mod;
    struct iotc_fwd_mem *m = f->mem;
    uint32_t next;

    m->now = now_ms;
    m->queued = false;
    if (m->subscribe) {
        subscribe_down(f);
    }
    next = local_step(f);
    publish_waiting(f);
    window_watch(f);
    if (m->stalled && m->stall_cause == IOTC_FWD_STALL_RATE) {
        next = (int32_t)(m->rate_again - next) < 0 ? m->rate_again : next;
    }
    sync_stats(f);
    return m->queued ? now_ms : next;
}

/* Once a connection: what the cloud won't take of what the forwarder
 * sends. QoS 1 up then waits (IOTC_FWD_STALL_QOS); retained QoS 1 up
 * waits for the next connection, and retained QoS 0 is dropped. */
static void cloud_limits(iotc_fwd_t *f)
{
    iotc_conn_info_t info;

    iotc_module_conn_info(f->c, &info);
    if ((info.server_max_qos == 0U || !info.server_retain) && IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t fl[2] = {
            IOTC_F_U32(IOTC_KEY_MAX_QOS, info.server_max_qos),
            IOTC_F_BOOL(IOTC_KEY_RETAIN, info.server_retain),
        };

        iotc_log(f->c, IOTC_LOG_WARN, IOTC_LOG_FWD_CLOUD_LIMITS, fl, 2);
    }
}

static void on_event(iotc_module_t *mod, const iotc_event_t *e)
{
    iotc_fwd_t *f = (iotc_fwd_t *)mod;
    struct iotc_fwd_mem *m = f->mem;

    m->now = iotc_module_now(f->c);
    if (e->type == IOTC_EV_PUBLISHED) {
        up_published(f, e);
    } else if (e->type == IOTC_EV_CONNECTED && e->u.connected.receive_max < f->cfg.window) {
        if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
            const iotc_log_field_t fl[2] = {
                IOTC_F_U32(IOTC_KEY_WINDOW, f->cfg.window),
                IOTC_F_U32(IOTC_KEY_LIMIT, e->u.connected.receive_max),
            };

            iotc_log(f->c, IOTC_LOG_WARN, IOTC_LOG_FWD_WINDOW, fl, 2);
        }
    }
    if (e->type == IOTC_EV_CONNECTED) {
        cloud_limits(f);
    }
    sync_stats(f);
}

/* --- Start --------------------------------------------------------------------- */

/* The configuration whole (FWD-35, FWD-10, FWD-20): false with *why. */
static bool check_config(const iotc_fwd_config_t *c, iotc_fwd_why_t *why, uint32_t *limit)
{
    size_t up = strlen(c->ns.local_up);
    size_t down = strlen(c->ns.local_down);

    *limit = 0;
    if (c->broker == NULL || c->max_rules > IOTC_FWD_RULES_MAX || c->max_message < 64U) {
        *why = IOTC_FWD_WHY_INVALID;
        return false;
    }
    if ((uint32_t)c->window + c->app_reserved_slots > IOTC_QOS1_SLOTS) {
        *why = IOTC_FWD_WHY_WINDOW;   /* FR-6 */
        *limit = IOTC_QOS1_SLOTS;
        return false;
    }
    /* A message as large as max_message, with the longest topic and its
     * properties, must fit the client's send queue up and its receive
     * buffer down. */
    if ((size_t)c->max_message + IOTC_TOPIC_MAX + 16U + IOTC_LEG_PROPS_MAX > IOTC_TX_QUEUE ||
        (size_t)c->max_message + IOTC_TOPIC_MAX + 16U + IOTC_LEG_PROPS_MAX > IOTC_MQTT_BUFFER) {
        *why = IOTC_FWD_WHY_MESSAGE_SIZE;
        *limit = IOTC_TX_QUEUE < IOTC_MQTT_BUFFER ? IOTC_TX_QUEUE : IOTC_MQTT_BUFFER;
        return false;
    }
    /* The local two mustn't overlap, or the forwarder could read back what
     * it writes. */
    if (!ns_ok(c->ns.local_up) || !ns_ok(c->ns.local_down) || up >= NS_MAX ||
        strncmp(c->ns.local_up, c->ns.local_down, up < down ? up : down) == 0) {
        *why = IOTC_FWD_WHY_NAMESPACE;
        return false;
    }
    return true;
}

/* A part of the memory block, which plan() aligned for any type. */
static void *part(uint8_t *block, size_t offset)
{
    return &block[offset];
}

/* The memory block's parts. */
static void place(iotc_fwd_t *f, uint8_t *block, const layout_t *l)
{
    struct iotc_fwd_mem *m = f->mem;
    const iotc_fwd_config_t *c = &f->cfg;

    iotc_fwd_rule_t *rules = part(block, l->rules);
    iotc_fwd_counts_t *counts = part(block, l->counts);

    for (size_t i = 0; i < 2U; i++) {
        m->rules[i].rules = &rules[i * c->max_rules];
        m->rules[i].max = c->max_rules;
        m->counts[i] = &counts[i * c->max_rules];
    }
    m->slots = part(block, l->slots);
    for (size_t i = 0; i < c->window; i++) {
        m->slots[i].payload = &block[l->payloads + i * c->max_message];
    }
    for (size_t i = 0; i < QOS0_BUFFERS; i++) {
        m->q0[i].payload = &block[l->payloads + (c->window + i) * c->max_message];
    }
    m->acks = part(block, l->acks);
    m->down = &block[l->down];
    m->scratch = (char *)&block[l->scratch];
}

static iotc_status_t init_leg(iotc_fwd_t *f, uint8_t *block, const layout_t *l)
{
    struct iotc_fwd_mem *m = f->mem;
    iotc_leg_config_t lc;

    (void)snprintf(m->local_filter, sizeof(m->local_filter), "%s#", f->cfg.ns.local_up);
    memset(&lc, 0, sizeof(lc));
    lc.client_id = f->cfg.client_id;
    lc.username = f->cfg.username;
    lc.password = f->cfg.password;
    lc.filter = m->local_filter;
    lc.session_expiry_s = f->cfg.session_expiry_s;
    lc.keep_alive_s = f->cfg.keep_alive_s;
    lc.receive_max = f->cfg.window;
    lc.out_max = f->cfg.window;
    lc.rx = &block[l->rx];
    lc.rx_size = rx_size(&f->cfg);
    lc.tx = &block[l->tx];
    lc.tx_size = tx_size(&f->cfg);
    lc.out_ids = part(block, l->out_ids);
    lc.on_message = up_message;
    lc.on_session = local_session;
    lc.on_puback = down_puback;
    lc.ctx = f;
    return iotc_leg_init(&m->leg, &lc) == IOTC_LEG_OK ? IOTC_OK : IOTC_E_ARG;
}

iotc_status_t iotc_fwd_init(iotc_fwd_t *f, iotc_t *c, const iotc_fwd_config_t *cfg, void *mem, size_t mem_len)
{
    struct iotc_fwd_mem *m;
    uint8_t *block = mem;
    iotc_fwd_why_t why = IOTC_FWD_WHY_INVALID;
    uint32_t limit = 0;
    iotc_status_t s;
    layout_t l;

    if (f == NULL || c == NULL || cfg == NULL || mem == NULL) {
        return IOTC_E_ARG;
    }
    memset(f, 0, sizeof(*f));
    f->c = c;
    f->cfg = *cfg;
    defaults(&f->cfg);
    if (f->cfg.publish_per_s == 0U) {
        f->cfg.publish_per_s = iotc_module_publish_rate(c);   /* the profile's, or none (FWD-18) */
    }
    if (!check_config(&f->cfg, &why, &limit)) {
        log_failed(c, why, limit);
        return IOTC_E_ARG;
    }
    if (!iotc_module_limit_set(c)) {
        log_failed(c, IOTC_FWD_WHY_PUBLISH_LIMIT, 0);
        return IOTC_E_ARG;
    }
    plan(&f->cfg, &l);
    if (mem_len < l.total) {
        log_failed(c, IOTC_FWD_WHY_MEMORY, (uint32_t)l.total);
        return IOTC_E_ARG;
    }
    memset(mem, 0, l.total);
    m = part(block, l.mem);
    f->mem = m;
    if (!cloud_ns(f->cfg.ns.cloud_up, "d2c/{serial}/", iotc_serial(c), m->ns_up, &m->ns_up_len) ||
        !cloud_ns(f->cfg.ns.cloud_down, "c2d/{serial}/", iotc_serial(c), m->ns_down, &m->ns_down_len) ||
        m->ns_down_len + 2U > sizeof(f->topic_down)) {
        f->mem = NULL;
        log_failed(c, IOTC_FWD_WHY_NAMESPACE, 0);
        return IOTC_E_ARG;
    }
    place(f, block, &l);
    m->backoff_ms = BACKOFF_MIN_MS;
    m->logged_state = IOTC_FWD_LOCAL_IDLE;
    if (init_leg(f, block, &l) != IOTC_OK) {
        f->mem = NULL;
        log_failed(c, IOTC_FWD_WHY_INVALID, 0);
        return IOTC_E_ARG;
    }

    f->recon_domain.name = "fwd";
    f->recon_domain.schema = 1;
    f->recon_domain.valid = recon_valid;
    f->recon_domain.apply = recon_apply;
    f->recon_domain.ctx = f;
    f->m.name = "fwd";
    f->m.on_connected = on_connected;
    f->m.on_event = on_event;
    f->m.on_step = on_step;
    s = iotc_attach(c, &f->m);
    if (s != IOTC_OK) {
        f->mem = NULL;
        return s;
    }
    /* Made on each connection (on_connected). Down: retained messages
     * only when the subscription is new, with
     * their retain flag as published (FWD-12). */
    memcpy(f->topic_down, m->ns_down, m->ns_down_len);   /* its length checked above */
    f->topic_down[m->ns_down_len] = '#';
    f->topic_down[m->ns_down_len + 1U] = '\0';
    f->sub_down.filter = f->topic_down;
    f->sub_down.qos = 1;
    f->sub_down.on_message = down_message;
    f->sub_down.ctx = f;
    f->sub_down.retain_handling = (uint8_t)IOTC_RETAIN_SEND_IF_NEW;
    f->sub_down.retain_as_published = true;
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t fl[3] = {
            IOTC_F_U32(IOTC_KEY_WINDOW, f->cfg.window),
            IOTC_F_U32(IOTC_KEY_BYTES, mem_len),
            IOTC_F_U32(IOTC_KEY_LIMIT, f->cfg.max_message),
        };

        iotc_log(c, IOTC_LOG_INFO, IOTC_LOG_FWD_STARTED, fl, 3);
    }
    sync_stats(f);
    return IOTC_OK;
}

iotc_status_t iotc_fwd_start(iotc_fwd_t *f, const iotc_fwd_transport_t *t)
{
    if (f == NULL || f->mem == NULL || t == NULL || t->open == NULL || t->connected == NULL || t->send == NULL ||
        t->recv == NULL || t->close == NULL || t->watch == NULL) {
        return IOTC_E_ARG;
    }
    if (f->mem->t != NULL) {
        return IOTC_E_STATE;
    }
    f->mem->t = t;
    f->mem->link = LINK_DOWN;
    f->mem->link_at = iotc_module_now(f->c);
    return IOTC_OK;
}

void iotc_fwd_stats(const iotc_fwd_t *f, iotc_fwd_stats_t *out)
{
    iotc_pal_t *pal;

    if (f == NULL || out == NULL) {
        return;
    }
    pal = iotc_module_pal(f->c);
    pal_lock(pal);
    *out = f->stats;
    pal_unlock(pal);
}

size_t iotc_fwd_rule_stats(const iotc_fwd_t *f, iotc_fwd_rule_stats_t *out, size_t n)
{
    const struct iotc_fwd_mem *m;
    iotc_pal_t *pal;
    size_t i = 0;

    if (f == NULL || f->mem == NULL || out == NULL) {
        return 0;
    }
    m = f->mem;
    pal = iotc_module_pal(f->c);
    pal_lock(pal);
    for (; i < n && i < m->rules[m->cur].n; i++) {
        out[i].name = m->rules[m->cur].rules[i].name;
        out[i].dir = m->rules[m->cur].rules[i].dir;
        out[i].counts = m->counts[m->cur][i];
    }
    pal_unlock(pal);
    return i;
}
