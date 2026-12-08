/*
 * The module interface (CLOUD-4, REG-8; api-design.md, section 4.5): hooks
 * into the loop, the gate on the application's publishes, and modules' own
 * publishes. Everything here runs in the client's loop.
 */
#include <string.h>

#include "core.h"
#include "iotc/iotc_module.h"
#include "iotc_time.h"

iotc_status_t iotc_attach(iotc_t *c, iotc_module_t *m)
{
    iotc_module_t **at;

    if (c == NULL || m == NULL) {
        return IOTC_E_ARG;
    }
    if (c->stats.steps != 0U) {
        return IOTC_E_STATE;   /* before the first step */
    }
    for (at = &c->modules; *at != NULL; at = &(*at)->next_) {
        if (*at == m) {
            return IOTC_E_STATE;
        }
    }
    m->next_ = NULL;
    m->gate_closed_ = false;
    *at = m;
    return IOTC_OK;
}

void iotc_module_gate(iotc_t *c, iotc_module_t *m, bool open)
{
    if (m->gate_closed_ != open) {
        return;   /* as it is already */
    }
    m->gate_closed_ = !open;
    pal_lock(c->pal);
    if (open) {
        c->gated--;
    } else {
        c->gated++;
    }
    pal_unlock(c->pal);
}

iotc_status_t iotc_module_publish(iotc_t *c, const iotc_module_t *m, const iotc_msg_t *msg, uint32_t *id)
{
    iotc_cmd_t cmd;
    iotc_status_t status;
    bool taken;

    if (c == NULL || m == NULL) {
        return IOTC_E_ARG;
    }
    status = iotc_publish_check(c, msg);
    if (status != IOTC_OK) {
        return status;
    }
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = IOTC_CMD_PUBLISH;
    cmd.u.msg = *msg;
    pal_lock(c->pal);
    taken = iotc_publish_take(c, msg->qos, &cmd.id);
    pal_unlock(c->pal);
    if (!taken) {
        return IOTC_E_FULL;
    }
    /* Not queued: it goes now, or the module tries again later. */
    if (!iotc_session_publish(c, &cmd)) {
        iotc_publish_untake(c, msg->qos);
        return IOTC_E_FULL;
    }
    if (id != NULL) {
        *id = cmd.id;
    }
    return IOTC_OK;
}

/* --- The hooks ---------------------------------------------------------------- */

void iotc_modules_connected(iotc_t *c, bool session_present)
{
    for (iotc_module_t *m = c->modules; m != NULL; m = m->next_) {
        if (m->on_connected != NULL) {
            m->on_connected(m, session_present);
        }
    }
}

void iotc_modules_disconnected(iotc_t *c)
{
    for (iotc_module_t *m = c->modules; m != NULL; m = m->next_) {
        if (m->on_disconnected != NULL) {
            m->on_disconnected(m);
        }
    }
}

void iotc_modules_event(iotc_t *c, const iotc_event_t *e)
{
    for (iotc_module_t *m = c->modules; m != NULL; m = m->next_) {
        if (m->on_event != NULL) {
            m->on_event(m, e);
        }
    }
}

bool iotc_modules_step(iotc_t *c, uint32_t *deadline)
{
    bool any = false;

    for (iotc_module_t *m = c->modules; m != NULL; m = m->next_) {
        if (m->on_step != NULL) {
            uint32_t d = m->on_step(m, c->now_ms);
            *deadline = any ? iotc_time_earlier(*deadline, d) : d;
            any = true;
        }
    }
    return any;
}
