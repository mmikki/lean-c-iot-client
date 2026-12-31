/*
 * lean-c-iot-client: the client's complete type, so the application can
 * allocate it, statically or on its own terms (api-design.md, section 12,
 * decision 1). Its size follows iotc_config.h (MEM-3).
 *
 * Everything here is private: the application uses only the functions in
 * iotc.h, and a field may change in any release. iotc.h includes this
 * file; nothing else should.
 */
#ifndef IOTC_PRIVATE_H
#define IOTC_PRIVATE_H

#include "iotc.h"

#include "core_mqtt.h"
#include "iotc_pal.h"


#if IOTC_MQTT_V311
/* The connect step's replay mode (src/core/mqtt_conn.c): MQTT_Connect()
 * reads a CONNACK already received, and its CONNECT is discarded. */
typedef struct {
    const uint8_t *rx;
    size_t rx_len, rx_pos;
    size_t tx_discard;          /* bytes sends still discard */
} iotc_replay_t;
#endif

/* The transport's state (src/core/transport.h). coreMQTT names it
 * NetworkContext_t. */
struct NetworkContext {
    iotc_pal_t *pal;
    bool open;                  /* a socket is open */
    bool failed;                /* every call fails until the next connect */
    bool drop_ack;              /* the packet being dropped is a QoS 1 PUBLISH: a PUBACK is owed */
    int32_t error;              /* the last error, for the log */
    bool alert;                 /* error is the number of a fatal alert from the server */
    uint8_t tx[IOTC_TX_QUEUE];  /* whole MQTT packets, waiting for the socket */
    size_t tx_len;
    /* Kept by coreMQTT's recv (src/core/session.c). */
    uint32_t rx_bytes;          /* bytes given to coreMQTT, wrapping */
    uint32_t discard;           /* bytes of a too large packet still to drop (MQTT-8) */
    /* What its PUBACK needs, read as the bytes pass (mqtt_conn.c). */
    uint32_t drop_pos;          /* bytes read of it after its length */
    uint16_t drop_topic;        /* its topic's length */
    uint16_t drop_id;           /* its packet ID */
#if IOTC_MQTT_V311
    iotc_replay_t *replay;      /* set only while MQTT_Connect() runs */
    uint32_t skip;              /* bytes coreMQTT 2.3.1 is told it dropped, within one read (mqtt_conn.c) */
#endif
};

/* Log modules with a level at run time: IDs 1 to 7 (docs/log-events.md). */
#define IOTC_LOG_MODULE_SLOTS 8

/* A command from another task, for the loop (API-2). */
typedef enum {
    IOTC_CMD_PUBLISH,
    IOTC_CMD_SUBSCRIBE,
    IOTC_CMD_UNSUBSCRIBE,
    IOTC_CMD_RESUBSCRIBE        /* the client's own, after a lost session (MQTT-6) */
} iotc_cmd_type_t;

typedef struct {
    iotc_cmd_type_t type;
    uint32_t id;                /* a publish's, for its event */
    uint32_t taken_ms;          /* a publish's: when iotc_publish() took it, for its expiry */
    union {
        iotc_msg_t msg;
        iotc_sub_t *sub;
    } u;
} iotc_cmd_t;

/* The QoS 1 places: IOTC_QOS1_SLOTS for the application, and one more that
 * only a module's publish may take. While the device is held, the
 * application's kept publishes wait with their places (REG-8), and what the
 * device tells about itself must still go. */
#define IOTC_QOS1_PLACES (IOTC_QOS1_SLOTS + 1)

/* A QoS 1 publish, from MQTT_Publish() to its PUBACK. The message stays the
 * application's (API-5); the slot keeps it to send again. */
typedef struct {
    bool used;
    bool module;                /* a module's own: it doesn't wait for the gate */
    bool send;                  /* to send (again) on this connection */
    bool dup;                   /* as a resend, with its packet ID (session resumed) */
    uint16_t packet_id;
    uint16_t waited_days;       /* since it was taken, not in taken_ms any more */
    uint32_t id;
    uint32_t order;             /* among the publishes first sent: they go again in it */
    uint32_t sent_ms;
    uint32_t taken_ms;          /* as iotc_cmd_t's, and waited_days later */
    iotc_msg_t msg;
} iotc_slot_t;

/* A SUBSCRIBE or UNSUBSCRIBE waiting for its acknowledgement. */
typedef struct {
    iotc_sub_t *sub;            /* NULL: free */
    iotc_cmd_type_t type;
    uint16_t packet_id;
    uint32_t sent_ms;
} iotc_sub_pending_t;

/* MQTT 5's CONNACK, with the server's properties. A longer one is refused. */
#define IOTC_CONNACK_MAX 128

/* CONNECT and CONNACK as steps (D-14, src/core/mqtt_conn.c). */
typedef struct {
    uint8_t connack[IOTC_CONNACK_MAX];
    size_t connack_len;         /* bytes read */
    size_t connack_total;       /* its whole length, once the header says; 0 before */
    size_t connect_len;
} iotc_mqtt_conn_t;

struct iotc_module;

struct iotc {
    iotc_pal_t *pal;
    iotc_config_t cfg;

    /* The connection (architecture, section 4.4). */
    iotc_conn_state_t state;
    iotc_reason_t reason;       /* why the state was entered */
    uint32_t now_ms;            /* the step's time */
    uint32_t entered_ms;        /* when the state was entered */
    uint32_t deadline_ms;       /* the state's time limit, or the backoff's end */
    bool more_work;             /* step again without waiting */
    bool want_connected;        /* iotc_connect() and iotc_disconnect(), under the PAL's lock */
    bool disconnect_sent;       /* DISCONNECT is queued (CONN-6) */
    bool refused;               /* a refusal that retrying won't fix (CONN-9) ... */
    uint32_t refused_at_ms;     /* ... at this time */
    uint8_t refusals;           /* refusals in a row, for the refused delay's limit (CONN-10) */
    uint32_t up_ms;             /* when the connection came up, CONNECTED entered, or was last counted */
    bool up_long;               /* counted: it has been up for over 24.8 days */
    uint8_t early_closes;       /* MQTT 3.1.1: closed soon after CONNACK, in a row (R-17) */
    bool config_waits;          /* the configuration's module drops changes (CMD-4); it takes no room here */
    uint32_t connected_ms;      /* connected time not yet counted in stats.connected_s */
    iotc_server_reason_t server;    /* the server's reason for ending the connection */
    char server_string[IOTC_REASON_STRING_MAX];

    /* Under the PAL's lock: written by any task, read by the loop. */
    iotc_cmd_t queue[IOTC_COMMAND_QUEUE_LEN];
    uint8_t queue_head;         /* the oldest */
    uint8_t queue_len;
    uint8_t qos1_reserved;      /* QoS 1 publishes queued or in a slot (MQTT-5) */
    uint32_t next_id;           /* the last publish id given */
    iotc_sub_t *subs;           /* subscribed or subscribing, in order */
    uint8_t gated;              /* modules holding the application's publishes (REG-8) */
    bool over_limit;            /* a publish refused for the limit, and no quiet minute since */
    /* What the application may still publish (MQTT-12), in thousandths: a
     * rate a second is so many thousandths a millisecond. */
    int64_t left_messages;
    int64_t left_bytes;         /* below 0: what the last message took too much */
    uint32_t left_ms;           /* as of this time */
    uint32_t over_limit_ms;     /* the last refusal */

    /* The loop's. */
    uint32_t next_order;        /* the next slot's order */
    uint32_t over_limit_told;   /* stats.over_limit, as of the last mqtt.within_limit */
    struct iotc_module *modules;    /* attached, in order */
    iotc_slot_t slots[IOTC_QOS1_PLACES];
    iotc_sub_pending_t sub_pending[IOTC_SUB_IN_FLIGHT];
    iotc_sub_t *resub_next;     /* the next subscription to subscribe again */
    bool resub_active;          /* subscribing again after a lost session */
    bool limit_set;             /* the integrator gave both rates of cfg.limit */
    uint16_t resub_ok;          /* of those, granted so far */
    uint32_t resub_from_ms;     /* the CONNACK that found the session lost */
    iotc_addr_t address;
    uint32_t backoff_limit;     /* the next reconnect delay's limit (conn.c) */
    /* The module interface's settings (iotc_module.h, CFG-8). */
    int8_t log_level[IOTC_LOG_MODULE_SLOTS];   /* by log module, at run time */
    bool over_limit_said;       /* over_limit, as the log has it */
    bool next_set;              /* settings for the next connection */
    uint16_t next_keep_alive_s;
    iotc_backoff_t next_backoff;

    /* coreMQTT and the transport under it. */
    struct NetworkContext net;
    MQTTContext_t mqtt;
    MQTTConnectInfo_t connect_info;
    MQTTPublishInfo_t will_info;    /* cfg.will's, for CONNECT (MQTT-9) */
    const MQTTPublishInfo_t *will;  /* &will_info, or NULL */
#if !IOTC_MQTT_V311
    MQTTPropBuilder_t connect_props;
    uint8_t connect_props_buf[16];  /* maximum packet size, problem information, session expiry */
#endif
    iotc_mqtt_conn_t conn;
    uint8_t buffer[IOTC_MQTT_BUFFER];
    MQTTPubAckInfo_t outgoing[IOTC_QOS1_PLACES];
    MQTTPubAckInfo_t incoming[IOTC_QOS1_SLOTS];

    char serial[IOTC_SERIAL_MAX + 1];  /* the IDevID's serialNumber (ID-10) */

    iotc_stats_t stats;
    iotc_peaks_t peaks;         /* since iotc_peaks_take() */
};

#endif /* IOTC_PRIVATE_H */
