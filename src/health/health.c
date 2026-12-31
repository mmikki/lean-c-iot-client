/*
 * The health report's module (HLT-2, HLT-4, HLT-5): what the application
 * tells it, from any task, and when a report goes. report.c writes it.
 * docs/api-design.md, section 48.
 */
#include <string.h>

#include "health_private.h"
#include "iotc_pal.h"

#define FIRST_WAIT_MS 300000U       /* between reports, unless the next is a regular one (48.5) */
#define DAY_MS 86400000U
#define SPREAD_MS 60000U            /* a fleet's reports after an outage, over a minute (48.4) */
#define AWAKE_MS 1000U              /* a radio is still on so long after a packet; and before a ping */
#define ROOM_MS 1000U               /* no room: again */
#define IDLE_MS 3600000U            /* nothing due: the uptime is counted at least so often */

static iotc_health_t *health_of(iotc_module_t *m)
{
    return (iotc_health_t *)m;
}

static bool reached(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

static uint32_t min_u32(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

/* --- From any task (HLT-4) -------------------------------------------------- */

void iotc_health_work(iotc_health_t *h, uint32_t expected, uint32_t done)
{
    pal_lock(iotc_module_pal(h->c));
    h->work_given = true;
    h->expected += expected;
    h->done += done;
    pal_unlock(iotc_module_pal(h->c));
}

/* Under the lock. Its item, or else a place for it: a free one, or one of a
 * problem that has ended, though nobody was told. NULL: none. */
static iotc_health_item_t *find(iotc_health_t *h, const char *code)
{
    iotc_health_item_t *place = NULL;

    for (size_t i = 0; i < IOTC_HEALTH_PROBLEMS; i++) {
        iotc_health_item_t *p = &h->problems[i];

        if (p->code != NULL && strcmp(p->code, code) == 0) {
            return p;
        }
        if (p->code == NULL ? place == NULL || place->code != NULL : !p->active && place == NULL) {
            place = p;
        }
    }
    return place;
}

iotc_status_t iotc_health_problem(iotc_health_t *h, const char *code, bool active)
{
    iotc_health_item_t *p;
    bool changed = false;
    bool full;

    if (!iotc_module_name_ok(code)) {
        return IOTC_E_ARG;
    }
    pal_lock(iotc_module_pal(h->c));
    p = find(h, code);
    full = p == NULL && active;
    if (p != NULL && active) {
        if (p->code == NULL || strcmp(p->code, code) != 0) {
            memset(p, 0, sizeof(*p));
            p->code = code;
            p->begun = true;
        }
        changed = !p->active;
        p->active = true;
        p->count++;
    } else if (p != NULL && p->code != NULL && p->active && strcmp(p->code, code) == 0) {
        changed = true;
        p->active = false;
        p->over = true;
    }
    if (changed && p != NULL) {
        p->told = false;
        h->changed = true;
    }
    pal_unlock(iotc_module_pal(h->c));
    if (changed) {
        pal_wake(iotc_module_pal(h->c));
    }
    return full ? IOTC_E_FULL : IOTC_OK;
}

void iotc_health_link_now(iotc_health_t *h, iotc_health_link_t type, bool up, bool asked)
{
    h->link.type = (uint8_t)type;
    if (h->link.up && !up && !asked) {
        h->link.downs++;
        h->link.lost_new = true;
    } else if (!h->link.up && up) {
        h->link.back_new = true;
    }
    h->link.up = up;
}

void iotc_health_link(iotc_health_t *h, iotc_health_link_t type, bool up)
{
    bool changed;

    pal_lock(iotc_module_pal(h->c));
    changed = h->link.up != up;
    if (h->link.said && h->link.type != (uint8_t)type) {
        h->link.switches++;
    }
    h->link.said = true;
    iotc_health_link_now(h, type, up, false);
    pal_unlock(iotc_module_pal(h->c));
    if (changed) {
        pal_wake(iotc_module_pal(h->c));
    }
}

/* --- Time --------------------------------------------------------------------- */

/* At each step, which come at least every IDLE_MS: neither the uptime nor
 * the time since the last report is hurt by the clock's wrap. */
static void count_time(iotc_health_t *h, uint32_t now)
{
    uint32_t passed = now - h->last_ms;

    h->last_ms = now;
    h->since_ms = min_u32(h->since_ms, 2U * DAY_MS) + min_u32(passed, 2U * DAY_MS);
    h->uptime_s += passed / 1000U;
    h->part_ms += passed % 1000U;
    if (h->part_ms >= 1000U) {
        h->part_ms -= 1000U;
        h->uptime_s++;
    }
}

/* The other tasks can't read the clock: a problem gets its time here, in
 * the step that iotc_health_problem() woke. Returns whether one changed. */
static bool time_problems(iotc_health_t *h)
{
    bool changed;

    pal_lock(iotc_module_pal(h->c));
    for (size_t i = 0; i < IOTC_HEALTH_PROBLEMS; i++) {
        iotc_health_item_t *p = &h->problems[i];

        if (p->begun) {
            p->since_s = h->uptime_s;
            p->begun = false;
        }
        if (p->over) {
            p->ended_s = h->uptime_s;
            p->over = false;
        }
    }
    changed = h->changed;
    pal_unlock(iotc_module_pal(h->c));
    return changed;
}

void iotc_health_link_times(iotc_health_t *h)
{
    if (h->link.down && h->link.back_new) {
        h->link.down = false;
        h->link.down_s += h->uptime_s - h->link.since_s;
    }
    if (h->link.lost_new && !h->link.up) {
        h->link.down = true;
        h->link.since_s = h->uptime_s;
    }
    h->link.lost_new = false;
    h->link.back_new = false;
}

static void time_connections(iotc_health_t *h)
{
    pal_lock(iotc_module_pal(h->c));
    iotc_health_link_times(h);
    if (h->modem_part != NULL) {
        h->modem_part->give_times(h->modem);
    }
    pal_unlock(iotc_module_pal(h->c));
}

/* --- What became of a report (48.6) ------------------------------------------------ */

static void failed(const iotc_health_t *h, iotc_health_why_t why, uint32_t delay_ms)
{
    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t f[2] = {
            IOTC_F_NAME(IOTC_KEY_HEALTH_WHY, why),
            IOTC_F_U32(IOTC_KEY_DELAY_MS, delay_ms),
        };

        iotc_log(h->c, IOTC_LOG_WARN, IOTC_LOG_HEALTH_FAILED, f, 2);
    }
}

static void not_arrived(iotc_health_t *h, iotc_health_why_t why)
{
    h->in_flight = false;
    h->failed_wait_ms = h->failed_wait_ms == 0U ? FIRST_WAIT_MS : min_u32(2U * h->failed_wait_ms, DAY_MS);
    failed(h, why, h->failed_wait_ms);
}

static void arrived(iotc_health_t *h)
{
    h->in_flight = false;
    h->failed_wait_ms = 0;
    memset(&h->peaks, 0, sizeof(h->peaks));
    /* A problem that comes and goes: each report about it waits longer. */
    h->problem_wait_ms = h->quiet ? FIRST_WAIT_MS : min_u32(2U * h->problem_wait_ms, 1000U * h->interval_s);
    pal_lock(iotc_module_pal(h->c));
    for (size_t i = 0; i < IOTC_HEALTH_PROBLEMS; i++) {
        iotc_health_item_t *p = &h->problems[i];

        if (p->told && !p->active) {
            memset(p, 0, sizeof(*p));
        }
    }
    if (h->modem_part != NULL) {
        h->modem_part->arrived(h->modem);
    }
    pal_unlock(iotc_module_pal(h->c));
}

static void on_event(iotc_module_t *m, const iotc_event_t *e)
{
    iotc_health_t *h = health_of(m);

    /* During iotc_module_publish() the ID isn't known yet: 0. An event then
     * is about the connection's end, which is this report's too. */
    if (e->type != IOTC_EV_PUBLISHED || !h->in_flight || (h->id != 0U && e->u.published.id != h->id)) {
        return;
    }
    if (e->u.published.result == IOTC_PUB_ACKNOWLEDGED) {
        arrived(h);
    } else {
        not_arrived(h, e->u.published.result == IOTC_PUB_REFUSED ? IOTC_HEALTH_WHY_REFUSED
                                                                 : IOTC_HEALTH_WHY_UNANSWERED);
    }
}

static void on_disconnected(iotc_module_t *m)
{
    iotc_health_t *h = health_of(m);

    h->telling = false;
    h->no_qos1 = false;
    if (h->in_flight) {
        /* Else the client would send it again on each connection. A server
         * that ends the connection for it would end them all. */
        iotc_module_give_up(h->c, h->id);
    }
    if (h->in_flight) {
        not_arrived(h, IOTC_HEALTH_WHY_UNANSWERED);   /* the connection ended inside send() */
    }
}

/* --- When a report goes (HLT-5) ------------------------------------------------------ */

static uint32_t send(iotc_health_t *h, uint32_t now, iotc_health_why_t why)
{
    iotc_msg_t msg;
    iotc_status_t status;
    uint32_t id = 0;

    memset(&msg, 0, sizeof(msg));
    msg.topic = h->topic;
    msg.topic_len = (uint16_t)strlen(h->topic);
    msg.payload = (const uint8_t *)h->payload;
    msg.payload_len = iotc_health_write(h);
    msg.qos = 1;
    h->in_flight = true;
    h->id = 0;
    status = iotc_module_publish(h->c, &h->m, &msg, &id);
    if (status == IOTC_E_FULL) {
        h->in_flight = false;
        pal_lock(iotc_module_pal(h->c));
        h->changed = h->changed || !h->quiet;   /* not told after all */
        pal_unlock(iotc_module_pal(h->c));
        return now + ROOM_MS;
    }
    h->since_ms = 0;
    h->ever = true;
    if (status != IOTC_OK) {
        not_arrived(h, IOTC_HEALTH_WHY_TOO_LARGE);
        return now + IDLE_MS;
    }
    if (h->in_flight) {
        h->id = id;
        if (IOTC_LOG_ON(IOTC_LOG_DEBUG)) {
            const iotc_log_field_t f[2] = {
                IOTC_F_NAME(IOTC_KEY_HEALTH_WHY, why),
                IOTC_F_U32(IOTC_KEY_BYTES, (uint32_t)msg.payload_len),
            };

            iotc_log(h->c, IOTC_LOG_DEBUG, IOTC_LOG_HEALTH_SENT, f, 2);
        }
    }
    return now + IDLE_MS;
}

/* The regular report takes the place of the ping nearest to its time, half
 * a keep-alive early or late, or follows a message once it is due. Without
 * pings, or with an interval shorter than the keep-alive, it goes at its
 * time. True: now. Else *next is when to look again. */
static bool regular_goes(const iotc_health_t *h, uint32_t now, uint32_t *next)
{
    const uint32_t interval_ms = 1000U * h->interval_s;
    iotc_traffic_t t;
    uint32_t half;
    uint32_t before_ping;

    iotc_module_traffic(h->c, &t);
    half = t.keep_alive_ms <= interval_ms ? t.keep_alive_ms / 2U : 0U;
    before_ping = t.ping_ms - AWAKE_MS;
    if (h->since_ms + half < interval_ms) {
        *next = now + (interval_ms - half - h->since_ms);
        return false;
    }
    if (half == 0U || h->since_ms >= interval_ms + half || reached(now, before_ping) ||
        (h->since_ms >= interval_ms && now - t.last_ms <= AWAKE_MS)) {
        return true;
    }
    *next = now + (h->since_ms < interval_ms ? interval_ms - h->since_ms : interval_ms + half - h->since_ms);
    if (reached(*next, before_ping)) {
        *next = before_ping;
    }
    return false;
}

/* Whether a report goes now, and why. Else *next is when to look again. */
static bool due(const iotc_health_t *h, uint32_t now, bool changed, iotc_health_why_t *why, uint32_t *next)
{
    uint32_t wait = h->failed_wait_ms;

    *why = IOTC_HEALTH_WHY_AGAIN;
    if (!h->ever) {
        *why = IOTC_HEALTH_WHY_START;
        return true;
    }
    if (wait == 0U) {
        *why = IOTC_HEALTH_WHY_REGULAR;
        if (regular_goes(h, now, next)) {
            return true;
        }
        if (!changed) {
            return false;
        }
        *why = IOTC_HEALTH_WHY_PROBLEM;
        wait = h->problem_wait_ms;
    }
    if (h->since_ms >= wait) {
        return true;
    }
    if (h->failed_wait_ms != 0U || reached(*next, now + (wait - h->since_ms))) {
        *next = now + (wait - h->since_ms);
    }
    return false;
}

static uint32_t random_ms(const iotc_health_t *h)
{
    uint8_t b[2];

    if (pal_random(iotc_module_pal(h->c), b, sizeof(b)) != IOTC_OK) {
        return 0;   /* no wait, rather than no report */
    }
    return (((uint32_t)b[0] << 8) | b[1]) % SPREAD_MS;
}

/* The server takes no QoS 1: said once, and nothing on this connection. */
static bool no_qos1(iotc_health_t *h)
{
    iotc_conn_info_t info;

    iotc_module_conn_info(h->c, &info);
    if (info.server_max_qos != 0U) {
        return false;
    }
    h->no_qos1 = true;
    failed(h, IOTC_HEALTH_WHY_NO_QOS1, 0);
    return true;
}

/* One that the client finds by itself: it begins or ends when is changes. */
static void own_problem(iotc_health_t *h, const char *code, bool is, bool *was)
{
    if (is != *was && iotc_health_problem(h, code, is) == IOTC_OK) {   /* else no place yet: the next step */
        *was = is;
    }
}

static uint32_t on_step(iotc_module_t *m, uint32_t now)
{
    iotc_health_t *h = health_of(m);
    iotc_health_why_t why;
    uint32_t next = now + IDLE_MS;
    bool changed;
    bool goes;

    count_time(h, now);
    own_problem(h, "publish_limit", iotc_module_over_limit(h->c), &h->over_limit);
    own_problem(h, "config_waits", iotc_module_config_waits(h->c), &h->config_waits);
    changed = time_problems(h);
    time_connections(h);
    if (!iotc_module_may_tell(h->c)) {
        h->telling = false;
        return next;
    }
    if (h->in_flight || h->no_qos1) {
        return next;
    }
    goes = due(h, now, changed, &why, &next);
    if (!h->telling) {
        /* What fell due while the device couldn't tell waits a random time,
         * and what falls due in that time goes with it. */
        h->telling = true;
        h->spread = goes;
        h->go_ms = now + (goes ? random_ms(h) : 0U);
    }
    if (h->spread) {
        if (!reached(now, h->go_ms)) {
            return h->go_ms;
        }
        h->spread = false;
        goes = true;   /* now, without waiting for a ping too */
    }
    if (goes && !no_qos1(h)) {
        next = send(h, now, why);
    }
    return next;
}

/* --- Starting (HLT-2) ------------------------------------------------------------------- */

static bool config_ok(const iotc_health_config_t *cfg)
{
    if ((cfg->n_sections != 0U && cfg->sections == NULL) || cfg->n_sections > IOTC_HEALTH_SECTIONS_MAX ||
        (cfg->interval_s != 0U &&
         (cfg->interval_s < IOTC_HEALTH_INTERVAL_MIN_S || cfg->interval_s > IOTC_HEALTH_INTERVAL_MAX_S))) {
        return false;
    }
    for (size_t i = 0; i < cfg->n_sections; i++) {
        const iotc_health_section_t *s = &cfg->sections[i];

        if (!iotc_module_name_ok(s->name) || iotc_health_reserved(s->name) || s->write == NULL) {
            return false;
        }
        for (size_t k = 0; k < i; k++) {
            if (strcmp(cfg->sections[k].name, s->name) == 0) {
                return false;
            }
        }
    }
    return true;
}

iotc_status_t iotc_health_init(iotc_health_t *h, iotc_t *c, const iotc_health_config_t *cfg)
{
    static const char up[] = "d2c/";
    static const char name[] = "/health";
    const char *serial;
    size_t len;

    if (h == NULL || c == NULL || cfg == NULL || !config_ok(cfg)) {
        return IOTC_E_ARG;
    }
    serial = iotc_serial(c);
    len = strlen(serial);
    if (len == 0U) {
        return IOTC_E_STATE;   /* before iotc_init() */
    }
    memset(h, 0, sizeof(*h));
    h->c = c;
    h->cfg = *cfg;
    if (h->cfg.interval_s == 0U) {
        h->cfg.interval_s = IOTC_HEALTH_INTERVAL_S;
    }
    h->interval_s = h->cfg.interval_s;   /* until the cloud sets another (domain.c) */
    h->problem_wait_ms = FIRST_WAIT_MS;
    h->last_ms = pal_now_ms(iotc_module_pal(c));
    memcpy(h->topic, up, sizeof(up) - 1U);
    memcpy(&h->topic[sizeof(up) - 1U], serial, len);
    memcpy(&h->topic[sizeof(up) - 1U + len], name, sizeof(name));
    if (!iotc_module_topic_ok(c, h->topic, strlen(h->topic), false)) {
        return IOTC_E_ARG;
    }
    h->m.name = "health";
    h->m.on_event = on_event;
    h->m.on_disconnected = on_disconnected;
    h->m.on_step = on_step;
    return iotc_attach(c, &h->m);
}
