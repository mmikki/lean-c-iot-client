/*
 * lean-c-iot-client: the module interface. Optional modules, such as
 * registration (REG-1), hook into the client here, besides using the public
 * API (CLOUD-4, architecture D-18). docs/api-design.md, section 4.5.
 *
 * Everything here runs in the client's loop.
 */
#ifndef IOTC_MODULE_H
#define IOTC_MODULE_H

#include <string.h>

#include "iotc.h"

typedef struct iotc_module {
    const char *name;
    /* Any hook may be NULL. */
    void (*on_connected)(struct iotc_module *m, bool session_present);
    void (*on_disconnected)(struct iotc_module *m);
    void (*on_event)(struct iotc_module *m, const iotc_event_t *e);
    /* Do what is due at now_ms; return the module's next deadline, which
     * the loop includes in its own (EVT-3). */
    uint32_t (*on_step)(struct iotc_module *m, uint32_t now_ms);
    struct iotc_module *next_;  /* the client's */
    bool gate_closed_;          /* the client's */
    bool held_;                 /* the client's */
} iotc_module_t;

/* Before the first step. Modules are called in the order attached. */
iotc_status_t iotc_attach(iotc_t *c, iotc_module_t *m);

/* A module's own publish: passes the gate, and doesn't queue. */
iotc_status_t iotc_module_publish(iotc_t *c, const iotc_module_t *m, const iotc_msg_t *msg, uint32_t *id);

/* The gate on the application's publishes (REG-8). Closed: iotc_publish()
 * fails at once with IOTC_E_GATED, and a publish already queued fails when
 * its turn comes. The gate is open only when every module that closed it
 * has opened it again. */
void iotc_module_gate(iotc_t *c, iotc_module_t *m, bool open);

/* The gate shut for a hold (REG-13): the subscriptions marked while_held
 * then pass it (REG-15). Only while every module that shut the gate holds
 * it so; a module that opens the gate is no longer holding. */
void iotc_module_hold(iotc_t *c, iotc_module_t *m, bool held);

/* A module's own subscription, as iotc_subscribe(): its messages pass the
 * gate, as the registration's and the configuration models' must
 * (REG-15). Any task, as iotc_subscribe(). */
iotc_status_t iotc_module_subscribe(iotc_t *c, iotc_sub_t *s);

/* Whether the gate is open: no module holds it closed, as once the
 * registration is stored (REG-8). A module that should wait for the
 * registration, such as configuration reconciliation, waits for it. */
bool iotc_module_gate_open(const iotc_t *c);

/* Whether the device may tell about itself: connected, and every module
 * that shut the gate has opened it or holds it (iotc_module_hold()), as
 * once the registration was answered, `stored` or `hold`. Always when
 * connected, in a product without registration. */
bool iotc_module_may_tell(const iotc_t *c);

/* --- A module's own work ------------------------------------------------------ */

/* The client's PAL, for what a module asks of it itself: random bytes, the
 * device's information. */
iotc_pal_t *iotc_module_pal(const iotc_t *c);

/* The client's MQTT buffer, for a module's work before the first step,
 * when no connection uses it: NULL after. */
uint8_t *iotc_module_scratch(iotc_t *c, size_t *len);

/* Whether name is one that the contract takes for a section or a code:
 * ^[a-z][a-z0-9_]{0,31}$ (common.schema.json). NULL isn't. */
bool iotc_module_name_ok(const char *name);

/* The time of the step that is running, for hooks other than on_step. */
uint32_t iotc_module_now(const iotc_t *c);

/* For a message that shouldn't wake a radio for itself alone. Only while
 * connected. */
typedef struct {
    uint32_t last_ms;           /* when the last packet was sent or received */
    uint32_t keep_alive_ms;     /* the server's, if it set a shorter one; 0: no pings */
    uint32_t ping_ms;           /* when the next ping goes, if nothing more is sent or received */
} iotc_traffic_t;
void iotc_module_traffic(const iotc_t *c, iotc_traffic_t *out);

/* Give up a QoS 1 publish of iotc_module_publish()'s without a PUBACK, which
 * would go again on the next connection. Its result is reported during the
 * call: IOTC_PUB_FAILED. Only from on_disconnected, or while not connected:
 * on a connection its PUBACK could still come. An id without such a publish
 * changes nothing. */
void iotc_module_give_up(iotc_t *c, uint32_t id);

/* Whether s is subscribed on this connection: its SUBACK has come, and
 * after a lost session it has been made again (MQTT-6), which gives no
 * event. false when not connected. */
bool iotc_module_subscribed(const iotc_t *c, const iotc_sub_t *s);

/* Checks before use, in any state (REG-3): a topic name, or a filter if
 * filter is set, within MQTT's rules and the profile's limits; and a
 * publish as iotc_publish() checks it, IOTC_OK, IOTC_E_ARG or
 * IOTC_E_TOO_LARGE, against the send buffer, and the server's limit too
 * once connected. */
bool iotc_module_topic_ok(const iotc_t *c, const char *topic, size_t len, bool filter);
iotc_status_t iotc_module_check_publish(const iotc_t *c, const iotc_msg_t *m);

/* Whether a publish that iotc_module_publish() refused as IOTC_E_TOO_LARGE
 * fits the client but not the server: the server's Maximum Packet Size,
 * from its CONNACK, is lower than the packet (CLOUD-8). If so, and limit
 * isn't NULL, the server's limit into it. Only for this connection: a
 * server's limit is never kept past it. False when not connected, and
 * with MQTT 3.1.1. */
bool iotc_module_over_server(const iotc_t *c, const iotc_msg_t *m, uint32_t *limit);

/* Whether iotc_publish() takes these properties (FWD-13): the content type
 * well-formed UTF-8 within IOTC_CONTENT_TYPE_MAX, the payload format 0 or
 * 1; none at all in the MQTT 3.1.1 build. NULL is taken. */
bool iotc_module_props_ok(const iotc_props_t *p);

/* The cloud profile's publish rate for one connection, a second, inbound
 * and outbound together, as AWS IoT Core counts it (CLOUD-2); 0 if it has
 * none. The client doesn't enforce it: a module that publishes much, such
 * as the forwarder, stays within it (FWD-18). */
uint16_t iotc_module_publish_rate(const iotc_t *c);

/* The application's publish limit (MQTT-12). Over it: refused, and not a
 * minute since without a refusal, as the log has it. */
bool iotc_module_over_limit(const iotc_t *c);
/* Whether the integrator gave both its rates, IOTC_NO_LIMIT being one too:
 * for a module that can't work well with the defaults, as the forwarder. */
bool iotc_module_limit_set(const iotc_t *c);
/* How long until iotc_publish() has room again after IOTC_E_RATE, in ms, a
 * minute at most: 0 now. */
uint32_t iotc_module_limit_wait(iotc_t *c);

/* The device drops changes of its configuration, as too many come (CMD-4).
 * The configuration's module says so, and the health report tells the
 * cloud: config_waits. */
void iotc_module_set_config_waits(iotc_t *c, bool waits);
bool iotc_module_config_waits(const iotc_t *c);

/* A log event (LOG-2), filtered by its module's level at run time (CFG-8):
 * pal/include/iotc_log_ids.h and docs/log-events.md list them. */
void iotc_log(iotc_t *c, iotc_log_level_t level, iotc_log_id_t id, const iotc_log_field_t *fields,
              uint8_t n_fields);

/* Whether events of a level are built in (LOG-3). A constant: put each
 * event's fields and iotc_log() in an if on it, and a build without the
 * level has none of their code. */
#define IOTC_LOG_ON(level) ((int)(level) <= IOTC_LOG_LEVEL)

/* Fields, for iotc_log(), built in place in an array's initializer. A name
 * is a value of the key's vocabulary. */
#define IOTC_F_U32(key, val) { (uint8_t)(key), (uint8_t)IOTC_FIELD_U32, { .u32 = (uint32_t)(val) } }
#define IOTC_F_I32(key, val) { (uint8_t)(key), (uint8_t)IOTC_FIELD_I32, { .i32 = (int32_t)(val) } }
#define IOTC_F_BOOL(key, val) { (uint8_t)(key), (uint8_t)IOTC_FIELD_BOOL, { .b = (val) } }
#define IOTC_F_NAME(key, val) { (uint8_t)(key), (uint8_t)IOTC_FIELD_NAME, { .u32 = (uint32_t)(val) } }
#define IOTC_F_STR(key, val) { (uint8_t)(key), (uint8_t)IOTC_FIELD_STR, { .str = { (val), strlen(val) } } }

/* --- For the client's own sections and domains (REG-10, CFG-8) -------------- */

/* Log levels at run time (the debug domain, CFG-8): the most detailed level
 * logged for a log module (docs/log-events.md, "Modules"), or
 * IOTC_LOG_LEVEL_OFF. A level more detailed than the build kept (LOG-3)
 * logs what the build kept. log_module 0 sets every module. Every module
 * starts at the build's IOTC_LOG_LEVEL. IOTC_E_ARG for an unknown module
 * or level. */
#define IOTC_LOG_LEVEL_OFF (-1)
iotc_status_t iotc_module_log_level(iotc_t *c, uint8_t log_module, int level);
int iotc_module_get_log_level(const iotc_t *c, uint8_t log_module);

/* MQTT settings that take effect from the next connection (the mqtt
 * domain, CFG-3, CFG-8). */
typedef struct {
    uint16_t keep_alive_s;
    iotc_backoff_t backoff;     /* every field set: none is a default here */
} iotc_mqtt_settings_t;

/* The settings the next connection will use: those set below, or else the
 * ones in use, iotc_init()'s after its defaults and the profile's limits. */
void iotc_module_mqtt_settings(const iotc_t *c, iotc_mqtt_settings_t *out);
/* Checked as iotc_init() checks its configuration, and against the
 * profile's keep-alive limits, without changing them: IOTC_E_ARG, and
 * nothing set, if any is wrong. Taken when the next connection starts;
 * the backoff then starts again from its base. */
iotc_status_t iotc_module_set_mqtt(iotc_t *c, const iotc_mqtt_settings_t *s);
/* The same checks, setting nothing: for a domain's check() (CFG-2). */
iotc_status_t iotc_module_check_mqtt(const iotc_t *c, const iotc_mqtt_settings_t *s);

/* The connection, for the registration's client section (REG-10), and
 * the server's limits for a module such as the forwarder (FWD-35). */
typedef struct {
    uint8_t mqtt_version;       /* 4 (3.1.1) or 5 */
    uint16_t tls_version;       /* 0x0303 (1.2) or 0x0304 (1.3); 0 before a handshake */
    uint32_t max_packet;        /* the largest packet the client receives (MQTT-8) */
    uint16_t server_receive_max; /* as IOTC_EV_CONNECTED's receive_max; 0 when not connected */
    /* What the server allows on this connection, from its CONNACK (MQTT 5);
     * when not connected, or with MQTT 3.1.1, everything the client uses. */
    uint8_t server_max_qos;     /* 0 or 1: the client publishes at QoS 1 at most */
    bool server_retain;         /* retained messages */
    bool server_wildcards;      /* wildcard subscriptions */
} iotc_conn_info_t;
void iotc_module_conn_info(const iotc_t *c, iotc_conn_info_t *out);

#endif /* IOTC_MODULE_H */
