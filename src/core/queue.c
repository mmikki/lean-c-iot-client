/*
 * The calls any task may make, and the command queue that carries them to
 * the loop (API-2, api-design.md, section 3). Each call checks its
 * arguments at once and fails at once: a full queue is IOTC_E_FULL, never
 * a wait. The queue, the QoS 1 count and the subscription list are under
 * the PAL's lock.
 *
 * iotc_connect() and iotc_disconnect() aren't queued: they are requests
 * for a state, so they can't fail for a full queue.
 */
#include <string.h>

#include "core.h"
#include "iotc_time.h"

#if IOTC_COMMAND_QUEUE_LEN < 1 || IOTC_COMMAND_QUEUE_LEN > 255
#error "IOTC_COMMAND_QUEUE_LEN must be 1 to 255"
#endif
#if IOTC_QOS1_SLOTS < 1 || IOTC_QOS1_SLOTS > 254
#error "IOTC_QOS1_SLOTS must be 1 to 254"
#endif

/* --- MQTT's rules for topics, and the profile's (MQTT-4, MQTT-10) -------- */

/* The length and levels a profile allows. */
static bool within_profile(const iotc_profile_t *p, const char *t, size_t len)
{
    size_t slashes = 0;

    if (len == 0U || len > IOTC_TOPIC_MAX) {
        return false;
    }
    if (p == NULL) {
        return true;
    }
    for (size_t i = 0; i < len; i++) {
        slashes += t[i] == '/' ? 1U : 0U;
    }
    return len <= p->topic_max && slashes <= p->slashes_max;
}

bool iotc_topic_name_ok(const iotc_profile_t *p, const char *t, size_t len)
{
    if (t == NULL || !within_profile(p, t, len)) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (t[i] == '+' || t[i] == '#' || t[i] == '\0') {
            return false;
        }
    }
    return true;
}

bool iotc_topic_filter_ok(const iotc_profile_t *p, const char *f, size_t len)
{
    if (f == NULL || !within_profile(p, f, len)) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        bool level_start = i == 0U || f[i - 1U] == '/';
        bool level_end = i + 1U == len || f[i + 1U] == '/';

        if (f[i] == '\0') {
            return false;
        }
        /* A wildcard is a whole level; '#' only the last. */
        if (f[i] == '+' && !(level_start && level_end)) {
            return false;
        }
        if (f[i] == '#' && !(level_start && i + 1U == len)) {
            return false;
        }
    }
    return true;
}

/* --- The queue -------------------------------------------------------------- */

/* Under the lock. */
static bool queued(const iotc_t *c, iotc_cmd_type_t type, const iotc_sub_t *s)
{
    for (uint8_t i = 0; i < c->queue_len; i++) {
        const iotc_cmd_t *q = &c->queue[(c->queue_head + i) % IOTC_COMMAND_QUEUE_LEN];
        if (q->type == type && q->u.sub == s) {
            return true;
        }
    }
    return false;
}

/* Under the lock. */
static bool in_list(const iotc_t *c, const iotc_sub_t *s)
{
    for (const iotc_sub_t *i = c->subs; i != NULL; i = i->next_) {
        if (i == s) {
            return true;
        }
    }
    return false;
}

/* Under the lock. */
static void push(iotc_t *c, const iotc_cmd_t *cmd)
{
    c->queue[(c->queue_head + c->queue_len) % IOTC_COMMAND_QUEUE_LEN] = *cmd;
    c->queue_len++;
}

bool iotc_queue_peek(iotc_t *c, iotc_cmd_t *out)
{
    bool any;

    pal_lock(c->pal);
    any = c->queue_len != 0U;
    if (any) {
        *out = c->queue[c->queue_head];
    }
    pal_unlock(c->pal);
    return any;
}

void iotc_queue_pop(iotc_t *c)
{
    pal_lock(c->pal);
    if (c->queue_len != 0U) {
        c->queue_head = (uint8_t)((c->queue_head + 1U) % IOTC_COMMAND_QUEUE_LEN);
        c->queue_len--;
    }
    pal_unlock(c->pal);
}

/* --- The calls ---------------------------------------------------------------- */

/* Well-formed UTF-8 without U+0000, as MQTT 5 requires of its strings
 * (1.5.4): no overlong forms, surrogates, or code points past U+10FFFF. */
bool iotc_utf8_ok(const uint8_t *s, size_t len)
{
    size_t i = 0;

    while (i < len) {
        uint8_t b = s[i];
        size_t more;
        uint32_t cp;

        if (b == 0U) {
            return false;
        }
        if (b < 0x80U) {
            i++;
            continue;
        }
        if (b >= 0xC2U && b <= 0xDFU) {
            more = 1U;
            cp = (uint32_t)b & 0x1FU;
        } else if (b >= 0xE0U && b <= 0xEFU) {
            more = 2U;
            cp = (uint32_t)b & 0x0FU;
        } else if (b >= 0xF0U && b <= 0xF4U) {
            more = 3U;
            cp = (uint32_t)b & 0x07U;
        } else {
            return false;
        }
        if (len - i <= more) {
            return false;
        }
        for (size_t k = 1; k <= more; k++) {
            if ((s[i + k] & 0xC0U) != 0x80U) {
                return false;
            }
            cp = (cp << 6) | (s[i + k] & 0x3FU);
        }
        if ((more == 2U && cp < 0x800U) || (more == 3U && (cp < 0x10000U || cp > 0x10FFFFU)) ||
            (cp >= 0xD800U && cp <= 0xDFFFU)) {
            return false;
        }
        i += more + 1U;
    }
    return true;
}

/* MQTT 5's properties (FWD-13): none in the MQTT 3.1.1 build. */
bool iotc_props_ok(const iotc_props_t *p)
{
    if (p == NULL) {
        return true;
    }
    if (IOTC_MQTT_V311) {
        return false;
    }
    if (p->content_type != NULL &&
        (p->content_type_len > IOTC_CONTENT_TYPE_MAX ||
         !iotc_utf8_ok((const uint8_t *)p->content_type, p->content_type_len))) {
        return false;
    }
    return p->payload_format <= 1U;
}

iotc_status_t iotc_publish_check(const iotc_t *c, const iotc_msg_t *m)
{
    if (m == NULL || !iotc_topic_name_ok(c->cfg.profile, m->topic, m->topic_len) || m->qos > 1U ||
        (m->payload == NULL && m->payload_len != 0U) || !iotc_props_ok(m->props)) {
        return IOTC_E_ARG;
    }
    if (m->payload_len > c->cfg.profile->payload_max || !iotc_publish_fits(c, m)) {
        return IOTC_E_TOO_LARGE;
    }
    return c->state == IOTC_CONNECTED ? IOTC_OK : IOTC_E_STATE;
}

bool iotc_publish_take(iotc_t *c, uint8_t qos, bool module, uint32_t *id)
{
    if (qos == 1U && c->qos1_reserved >= (module ? IOTC_QOS1_PLACES : IOTC_QOS1_SLOTS)) {
        return false;
    }
    c->next_id = c->next_id == UINT32_MAX ? 1U : c->next_id + 1U;
    *id = c->next_id;
    if (qos == 1U) {
        c->qos1_reserved++;
    }
    return true;
}

void iotc_publish_untake(iotc_t *c, uint8_t qos)
{
    pal_lock(c->pal);
    if (qos == 1U && c->qos1_reserved != 0U) {
        c->qos1_reserved--;
    }
    pal_unlock(c->pal);
}

/* --- What the application may publish (MQTT-12; api-design.md, section 54) --- */

#if IOTC_LIMIT_MESSAGES_PER_S < 1 || IOTC_LIMIT_BYTES_PER_S < 1 || IOTC_LIMIT_RESERVE_S < 1
#error "the publish limit's defaults are at least 1; IOTC_NO_LIMIT is none"
#endif

/* The reserve is a day's worth at most, and no more than a day is added at
 * once: 2^32 a second for a day, in thousandths, is under 2^59. IOTC_NO_LIMIT
 * is no special case: no device sends 2^32 messages, or bytes, a second. */
#define DAY_S 86400U
#define THOUSAND 1000

/* It is over once this long has passed without a refusal. */
#define LIMIT_QUIET_MS 60000U

/* Under the lock: add what ms brought, up to the reserve. */
static void refill(int64_t *left, uint32_t per_s, uint32_t reserve_s, uint32_t ms)
{
    int64_t most = (int64_t)per_s * reserve_s * THOUSAND;

    *left += (int64_t)per_s * ms;
    if (*left > most) {
        *left = most;
    }
}

/* Under the lock, as is reading the clock for now: a task that read it
 * before another one's publish would else seem to come weeks later. A
 * message goes if any bytes are left, and the next ones wait for what it
 * took too much: so one larger than the whole reserve can go too. */
static bool limit_room(iotc_t *c, uint32_t now)
{
    const iotc_publish_limit_t *l = &c->cfg.limit;
    uint32_t ms = now - c->left_ms;

    ms = ms < DAY_S * 1000U ? ms : DAY_S * 1000U;
    refill(&c->left_messages, l->messages_per_s, l->reserve_s, ms);
    refill(&c->left_bytes, l->bytes_per_s, l->reserve_s, ms);
    c->left_ms = now;
    return c->left_messages >= THOUSAND && c->left_bytes > 0;
}

void iotc_limit_init(iotc_t *c)
{
    iotc_publish_limit_t *l = &c->cfg.limit;
    uint32_t now = pal_now_ms(c->pal);

    c->limit_set = l->messages_per_s != 0U && l->bytes_per_s != 0U;
    if (l->messages_per_s == 0U) {
        l->messages_per_s = IOTC_LIMIT_MESSAGES_PER_S;
    }
    if (l->bytes_per_s == 0U) {
        l->bytes_per_s = IOTC_LIMIT_BYTES_PER_S;
    }
    if (l->reserve_s == 0U) {
        l->reserve_s = IOTC_LIMIT_RESERVE_S;
    } else if (l->reserve_s > DAY_S) {
        l->reserve_s = DAY_S;
    }
    c->left_ms = now - DAY_S * 1000U;   /* a day's worth: the reserve is full */
    (void)limit_room(c, now);
}

/* Under the lock: a message is taken. */
static void limit_spend(iotc_t *c, const iotc_msg_t *m)
{
    c->left_messages -= THOUSAND;
    c->left_bytes -= ((int64_t)m->topic_len + (int64_t)m->payload_len) * THOUSAND;
}

/* Under the lock: a message is refused. Whether it is the first: the loop
 * is to say so. */
static bool limit_refuse(iotc_t *c, uint32_t now)
{
    bool first = !c->over_limit;

    c->over_limit = true;
    c->over_limit_ms = now;
    c->stats.over_limit++;
    return first;
}

bool iotc_limit_step(iotc_t *c, uint32_t *deadline_ms)
{
    uint32_t count;
    bool over;

    pal_lock(c->pal);
    if (c->over_limit && iotc_time_reached(c->now_ms, c->over_limit_ms + LIMIT_QUIET_MS)) {
        c->over_limit = false;
    }
    over = c->over_limit;
    count = c->stats.over_limit;
    *deadline_ms = c->over_limit_ms + LIMIT_QUIET_MS;
    pal_unlock(c->pal);

    if (over && !c->over_limit_said && IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t f[2] = {
            IOTC_F_U32(IOTC_KEY_LIMIT, c->cfg.limit.messages_per_s),
            IOTC_F_U32(IOTC_KEY_BYTES, c->cfg.limit.bytes_per_s),
        };

        iotc_log(c, IOTC_LOG_WARN, IOTC_LOG_MQTT_OVER_LIMIT, f, 2);
    }
    if (!over && c->over_limit_said) {
        if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
            const iotc_log_field_t f[1] = {
                IOTC_F_U32(IOTC_KEY_COUNT, count - c->over_limit_told),
            };

            iotc_log(c, IOTC_LOG_INFO, IOTC_LOG_MQTT_WITHIN_LIMIT, f, 1);
        }
        c->over_limit_told = count;
    }
    c->over_limit_said = over;
    return over;
}

bool iotc_module_over_limit(const iotc_t *c)
{
    return c->over_limit_said;
}

bool iotc_module_limit_set(const iotc_t *c)
{
    return c->limit_set;
}

uint32_t iotc_module_limit_wait(iotc_t *c)
{
    const iotc_publish_limit_t *l = &c->cfg.limit;
    int64_t wait = 0;
    int64_t bytes_wait = 0;

    pal_lock(c->pal);
    if (!limit_room(c, pal_now_ms(c->pal))) {
        if (c->left_messages < THOUSAND) {
            wait = (THOUSAND - c->left_messages + l->messages_per_s - 1) / l->messages_per_s;
        }
        if (c->left_bytes <= 0) {
            bytes_wait = -c->left_bytes / l->bytes_per_s + 1;
        }
    }
    pal_unlock(c->pal);
    wait = wait > bytes_wait ? wait : bytes_wait;
    return wait < (int64_t)LIMIT_QUIET_MS ? (uint32_t)wait : LIMIT_QUIET_MS;
}

/* --- Publishing ------------------------------------------------------------------ */

iotc_status_t iotc_publish(iotc_t *c, const iotc_msg_t *m, uint32_t *id)
{
    iotc_cmd_t cmd;
    iotc_status_t status;
    bool wake = true;

    if (c == NULL) {
        return IOTC_E_ARG;
    }
    status = iotc_publish_check(c, m);
    if (status != IOTC_OK) {
        return status;
    }
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = IOTC_CMD_PUBLISH;
    cmd.u.msg = *m;

    pal_lock(c->pal);
    cmd.taken_ms = pal_now_ms(c->pal);   /* the expiry counts from here (FWD-13) */
    if (c->gated != 0U) {
        status = IOTC_E_GATED;   /* a module holds the application's publishes (REG-8) */
    } else if (!limit_room(c, cmd.taken_ms)) {
        status = IOTC_E_RATE;
        wake = limit_refuse(c, cmd.taken_ms);
    } else if (c->queue_len == IOTC_COMMAND_QUEUE_LEN || !iotc_publish_take(c, m->qos, false, &cmd.id)) {
        status = IOTC_E_FULL;
    } else {
        push(c, &cmd);
        limit_spend(c, m);
    }
    pal_unlock(c->pal);
    if (status != IOTC_OK) {
        if (status == IOTC_E_RATE && wake) {
            pal_wake(c->pal);
        }
        return status;
    }
    if (id != NULL) {
        *id = cmd.id;
    }
    pal_wake(c->pal);
    return IOTC_OK;
}

static iotc_status_t queue_sub(iotc_t *c, iotc_sub_t *s, iotc_cmd_type_t type)
{
    iotc_cmd_t cmd;
    iotc_status_t status = IOTC_OK;

    if (c->state != IOTC_CONNECTED) {
        return IOTC_E_STATE;
    }
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = type;
    cmd.u.sub = s;

    pal_lock(c->pal);
    if (queued(c, IOTC_CMD_SUBSCRIBE, s) || queued(c, IOTC_CMD_UNSUBSCRIBE, s) ||
        in_list(c, s) != (type == IOTC_CMD_UNSUBSCRIBE)) {
        status = IOTC_E_STATE;   /* subscribed already, or not subscribed */
    } else if (c->queue_len == IOTC_COMMAND_QUEUE_LEN) {
        status = IOTC_E_FULL;
    } else {
        push(c, &cmd);
    }
    pal_unlock(c->pal);
    if (status == IOTC_OK) {
        pal_wake(c->pal);
    }
    return status;
}

/* A subscription, the application's or a module's: a module's passes
 * the gate (REG-15). Set before it is queued, so it holds from its first
 * message. */
static iotc_status_t subscribe_as(iotc_t *c, iotc_sub_t *s, bool module)
{
    if (c == NULL || s == NULL || s->filter == NULL || !iotc_topic_filter_ok(c->cfg.profile, s->filter, strlen(s->filter)) ||
        s->qos > 1U || s->on_message == NULL || s->retain_handling > (uint8_t)IOTC_RETAIN_DONT_SEND ||
        (IOTC_MQTT_V311 && (s->retain_handling != 0U || s->retain_as_published))) {
        return IOTC_E_ARG;
    }
    s->module_ = module;
    return queue_sub(c, s, IOTC_CMD_SUBSCRIBE);
}

iotc_status_t iotc_subscribe(iotc_t *c, iotc_sub_t *s)
{
    return subscribe_as(c, s, false);
}

iotc_status_t iotc_module_subscribe(iotc_t *c, iotc_sub_t *s)
{
    return subscribe_as(c, s, true);
}

iotc_status_t iotc_unsubscribe(iotc_t *c, iotc_sub_t *s)
{
    if (c == NULL || s == NULL) {
        return IOTC_E_ARG;
    }
    return queue_sub(c, s, IOTC_CMD_UNSUBSCRIBE);
}

/* Subscribed on this connection: in the list, with nothing queued or in
 * flight for it, and not still to be made again after a lost session. */
bool iotc_module_subscribed(const iotc_t *c, const iotc_sub_t *s)
{
    bool held;

    if (c == NULL || s == NULL || c->state != IOTC_CONNECTED) {
        return false;
    }
    for (size_t i = 0; i < IOTC_SUB_IN_FLIGHT; i++) {
        if (c->sub_pending[i].sub == s) {
            return false;
        }
    }
    for (const iotc_sub_t *i = c->resub_next; i != NULL; i = i->next_) {
        if (i == s) {
            return false;
        }
    }
    pal_lock(c->pal);
    held = in_list(c, s) && !queued(c, IOTC_CMD_SUBSCRIBE, s) && !queued(c, IOTC_CMD_UNSUBSCRIBE, s);
    pal_unlock(c->pal);
    return held;
}

/* --- The subscription list: the loop changes it, under the lock ------------- */

void iotc_subs_append(iotc_t *c, iotc_sub_t *s)
{
    iotc_sub_t **at = &c->subs;

    pal_lock(c->pal);
    while (*at != NULL) {
        at = &(*at)->next_;
    }
    s->next_ = NULL;
    *at = s;
    pal_unlock(c->pal);
}

void iotc_subs_remove(iotc_t *c, iotc_sub_t *s)
{
    pal_lock(c->pal);
    if (c->resub_next == s) {
        c->resub_next = s->next_;   /* subscribing again goes on after it */
    }
    for (iotc_sub_t **at = &c->subs; *at != NULL; at = &(*at)->next_) {
        if (*at == s) {
            *at = s->next_;
            s->next_ = NULL;
            break;
        }
    }
    pal_unlock(c->pal);
}
