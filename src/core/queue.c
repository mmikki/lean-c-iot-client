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

#if IOTC_COMMAND_QUEUE_LEN < 1 || IOTC_COMMAND_QUEUE_LEN > 255
#error "IOTC_COMMAND_QUEUE_LEN must be 1 to 255"
#endif
#if IOTC_QOS1_SLOTS < 1 || IOTC_QOS1_SLOTS > 255
#error "IOTC_QOS1_SLOTS must be 1 to 255"
#endif

/* --- MQTT's rules for topics (MQTT-4, MQTT-10; the profiles' in 3d) ------ */

bool iotc_topic_name_ok(const char *t, size_t len)
{
    if (t == NULL || len == 0U || len > IOTC_TOPIC_MAX) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (t[i] == '+' || t[i] == '#' || t[i] == '\0') {
            return false;
        }
    }
    return true;
}

bool iotc_topic_filter_ok(const char *f, size_t len)
{
    if (f == NULL || len == 0U || len > IOTC_TOPIC_MAX) {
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

iotc_status_t iotc_publish(iotc_t *c, const iotc_msg_t *m, uint32_t *id)
{
    iotc_cmd_t cmd;
    iotc_status_t status = IOTC_OK;

    if (c == NULL || m == NULL || !iotc_topic_name_ok(m->topic, m->topic_len) || m->qos > 1U ||
        (m->payload == NULL && m->payload_len != 0U)) {
        return IOTC_E_ARG;
    }
    if (!iotc_publish_fits(c, m)) {
        return IOTC_E_TOO_LARGE;
    }
    if (c->state != IOTC_CONNECTED) {
        return IOTC_E_STATE;
    }
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = IOTC_CMD_PUBLISH;
    cmd.u.msg = *m;

    pal_lock(c->pal);
    if (c->queue_len == IOTC_COMMAND_QUEUE_LEN || (m->qos == 1U && c->qos1_reserved == IOTC_QOS1_SLOTS)) {
        status = IOTC_E_FULL;
    } else {
        c->next_id = c->next_id == UINT32_MAX ? 1U : c->next_id + 1U;
        cmd.id = c->next_id;
        if (m->qos == 1U) {
            c->qos1_reserved++;
        }
        push(c, &cmd);
    }
    pal_unlock(c->pal);
    if (status != IOTC_OK) {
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

iotc_status_t iotc_subscribe(iotc_t *c, iotc_sub_t *s)
{
    if (c == NULL || s == NULL || s->filter == NULL || !iotc_topic_filter_ok(s->filter, strlen(s->filter)) ||
        s->qos > 1U || s->on_message == NULL) {
        return IOTC_E_ARG;
    }
    return queue_sub(c, s, IOTC_CMD_SUBSCRIBE);
}

iotc_status_t iotc_unsubscribe(iotc_t *c, iotc_sub_t *s)
{
    if (c == NULL || s == NULL) {
        return IOTC_E_ARG;
    }
    return queue_sub(c, s, IOTC_CMD_UNSUBSCRIBE);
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
