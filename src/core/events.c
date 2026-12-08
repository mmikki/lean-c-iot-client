/*
 * Events to the application (api-design.md, section 4.4), and the log
 * events (LOG-2, docs/log-events.md).
 */
#include <string.h>

#include "core.h"

const char *iotc_state_name(iotc_conn_state_t s)
{
    switch (s) {
    case IOTC_IDLE: return "idle";
    case IOTC_RESOLVING: return "resolving";
    case IOTC_TCP_CONNECTING: return "tcp_connecting";
    case IOTC_TLS_HANDSHAKE: return "tls_handshake";
    case IOTC_MQTT_CONNECTING: return "mqtt_connecting";
    case IOTC_CONNECTED: return "connected";
    case IOTC_DISCONNECTING: return "disconnecting";
    case IOTC_BACKOFF: return "backoff";
    }
    return "?";
}

const char *iotc_reason_name(iotc_reason_t r)
{
    switch (r) {
    case IOTC_REASON_NONE: return "none";
    case IOTC_REASON_RESOLVE: return "resolve";
    case IOTC_REASON_TCP: return "tcp";
    case IOTC_REASON_TLS: return "tls";
    case IOTC_REASON_TLS_VERIFY: return "tls_verify";
    case IOTC_REASON_TLS_ALERT: return "tls_alert";
    case IOTC_REASON_IDENTITY: return "identity";
    case IOTC_REASON_CONNACK_REFUSED: return "connack_refused";
    case IOTC_REASON_CONNACK_TIMEOUT: return "connack_timeout";
    case IOTC_REASON_LOST: return "lost";
    case IOTC_REASON_PING_TIMEOUT: return "ping_timeout";
    case IOTC_REASON_SERVER_DISCONNECT: return "server_disconnect";
    case IOTC_REASON_REFUSED: return "refused";
    case IOTC_REASON_APP: return "app";
    }
    return "?";
}

void iotc_emit(iotc_t *c, const iotc_event_t *e)
{
    if (c->cfg.on_event != NULL) {
        c->cfg.on_event(c->cfg.event_ctx, e);
    }
}

void iotc_log(iotc_t *c, iotc_log_level_t level, const char *event, const iotc_log_field_t *fields,
              uint8_t n_fields)
{
    iotc_log_event_t e;

    e.level = level;
    e.module = "core";
    e.event = event;
    e.fields = fields;
    e.n_fields = n_fields;
    pal_log(c->pal, &e);
}

iotc_log_field_t iotc_field_u32(const char *key, uint32_t v)
{
    iotc_log_field_t f;

    memset(&f, 0, sizeof(f));
    f.key = key;
    f.type = IOTC_FIELD_U32;
    f.v.u32 = v;
    return f;
}

iotc_log_field_t iotc_field_i32(const char *key, int32_t v)
{
    iotc_log_field_t f;

    memset(&f, 0, sizeof(f));
    f.key = key;
    f.type = IOTC_FIELD_I32;
    f.v.i32 = v;
    return f;
}

iotc_log_field_t iotc_field_str(const char *key, const char *s)
{
    iotc_log_field_t f;

    memset(&f, 0, sizeof(f));
    f.key = key;
    f.type = IOTC_FIELD_STR;
    f.v.str.s = s;
    f.v.str.len = strlen(s);
    return f;
}

iotc_log_field_t iotc_field_bool(const char *key, bool v)
{
    iotc_log_field_t f;

    memset(&f, 0, sizeof(f));
    f.key = key;
    f.type = IOTC_FIELD_BOOL;
    f.v.b = v;
    return f;
}
