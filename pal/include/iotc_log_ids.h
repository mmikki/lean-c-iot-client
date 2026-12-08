/*
 * The log contract's numbers (LOG-2, docs/log-events.md): event IDs, field
 * keys and the names of values, in one list. The core logs numbers only
 * (LOG-3); a PAL that prints names links iotc_log_names.c, made from this
 * list, and scripts/log_decode.py reads this file to decode a device's
 * compact records.
 *
 * Numbers are never reused or changed within a contract version: a change
 * here is a change to the contract. Each list item is one line of the form
 * X(SYMBOL, number, "name") or, for keys, X(SYMBOL, number, "name",
 * VOCABULARY), which the decoder parses: keep that form.
 */
#ifndef IOTC_LOG_IDS_H
#define IOTC_LOG_IDS_H

#define IOTC_LOG_CONTRACT_VERSION 1U

/* Modules: an event ID's high byte. */
#define IOTC_LOG_MODULES(X) \
    X(IOTC_LOG_MODULE_CORE, 1, "core") \
    X(IOTC_LOG_MODULE_IDENTITY, 2, "identity") \
    X(IOTC_LOG_MODULE_REG, 3, "reg")

/* Events: the module in the high byte. */
#define IOTC_LOG_EVENTS(X) \
    X(IOTC_LOG_CONTRACT, 0x0101, "log.contract") \
    X(IOTC_LOG_CONN_STATE, 0x0102, "conn.state") \
    X(IOTC_LOG_CONN_FAILED, 0x0103, "conn.failed") \
    X(IOTC_LOG_CONN_CLOSED, 0x0104, "conn.closed") \
    X(IOTC_LOG_DNS_RESOLVED, 0x0105, "dns.resolved") \
    X(IOTC_LOG_TCP_CONNECTED, 0x0106, "tcp.connected") \
    X(IOTC_LOG_MQTT_CONNECT_SENT, 0x0107, "mqtt.connect_sent") \
    X(IOTC_LOG_MQTT_CONNACK, 0x0108, "mqtt.connack") \
    X(IOTC_LOG_MQTT_SESSION, 0x0109, "mqtt.session") \
    X(IOTC_LOG_MQTT_REFUSED, 0x010A, "mqtt.refused") \
    X(IOTC_LOG_MQTT_DROPPED, 0x010B, "mqtt.dropped") \
    X(IOTC_LOG_MQTT_UNMATCHED, 0x010C, "mqtt.unmatched") \
    X(IOTC_LOG_IDENTITY_OPENED, 0x0201, "identity.opened") \
    X(IOTC_LOG_IDENTITY_FAILED, 0x0202, "identity.failed") \
    X(IOTC_LOG_REG_STATE, 0x0301, "reg.state") \
    X(IOTC_LOG_REG_SENT, 0x0302, "reg.sent") \
    X(IOTC_LOG_REG_ACK, 0x0303, "reg.ack") \
    X(IOTC_LOG_REG_IGNORED, 0x0304, "reg.ignored") \
    X(IOTC_LOG_REG_FAILED, 0x0305, "reg.failed") \
    X(IOTC_LOG_CFG_HANDLED, 0x0306, "cfg.handled")

/* Vocabularies: what names a key's values. NONE: the value is itself. */
#define IOTC_LOG_VOCABS(X) \
    X(IOTC_VOCAB_NONE, 0, "none") \
    X(IOTC_VOCAB_STATE, 1, "state") \
    X(IOTC_VOCAB_REASON, 2, "reason") \
    X(IOTC_VOCAB_DETAIL, 3, "detail") \
    X(IOTC_VOCAB_OPERATION, 4, "operation") \
    X(IOTC_VOCAB_MQTT_STATUS, 5, "mqtt_status") \
    X(IOTC_VOCAB_ID_CHECK, 6, "id_check") \
    X(IOTC_VOCAB_REG_STATE, 7, "reg_state") \
    X(IOTC_VOCAB_REG_RESULT, 8, "reg_result") \
    X(IOTC_VOCAB_REG_WHY, 9, "reg_why") \
    X(IOTC_VOCAB_CFG_RESULT, 10, "cfg_result")

/* Field keys, shared by every module. */
#define IOTC_LOG_KEYS(X) \
    X(IOTC_KEY_VERSION, 1, "version", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_STATE, 2, "state", IOTC_VOCAB_STATE) \
    X(IOTC_KEY_REASON, 3, "reason", IOTC_VOCAB_REASON) \
    X(IOTC_KEY_DETAIL, 4, "detail", IOTC_VOCAB_DETAIL) \
    X(IOTC_KEY_STATUS, 5, "status", IOTC_VOCAB_MQTT_STATUS) \
    X(IOTC_KEY_ERROR, 6, "error", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_DELAY_MS, 7, "delay_ms", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_REASON_CODE, 8, "reason_code", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_STABLE, 9, "stable", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_HOST, 10, "host", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_MS, 11, "ms", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_BYTES, 12, "bytes", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_CLEAN_SESSION, 13, "clean_session", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_SESSION_PRESENT, 14, "session_present", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_RESEND, 15, "resend", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_REPUBLISH, 16, "republish", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_OPERATION, 17, "operation", IOTC_VOCAB_OPERATION) \
    X(IOTC_KEY_TOPIC_LEN, 18, "topic_len", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_CHECK, 19, "check", IOTC_VOCAB_ID_CHECK) \
    X(IOTC_KEY_KEY_BITS, 20, "key_bits", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_CERTS, 21, "certs", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_LIMIT, 22, "limit", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_REG_STATE, 23, "reg_state", IOTC_VOCAB_REG_STATE) \
    X(IOTC_KEY_REQ, 24, "req", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_ATTEMPT, 25, "attempt", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_RESULT, 26, "result", IOTC_VOCAB_REG_RESULT) \
    X(IOTC_KEY_WHY, 27, "why", IOTC_VOCAB_REG_WHY) \
    X(IOTC_KEY_SECTION, 28, "section", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_DOMAIN, 29, "domain", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_CFG_RESULT, 30, "cfg_result", IOTC_VOCAB_CFG_RESULT)

/* The values' names, as X(VOCABULARY, value, "name"). STATE, REASON and
 * OPERATION follow iotc_conn_state_t, iotc_reason_t and iotc_operation_t;
 * DETAIL and ID_CHECK iotc_detail_t and iotc_id_check_t below;
 * MQTT_STATUS follows coreMQTT 5.0.2's MQTTStatus_t; REG_STATE
 * iotc_reg_state_t, CFG_RESULT iotc_cfg_result_t, and REG_WHY
 * iotc_reg_why_t below. The unit tests check
 * them against the enums. */
#define IOTC_LOG_VALUES(X) \
    X(IOTC_VOCAB_STATE, 0, "idle") \
    X(IOTC_VOCAB_STATE, 1, "resolving") \
    X(IOTC_VOCAB_STATE, 2, "tcp_connecting") \
    X(IOTC_VOCAB_STATE, 3, "tls_handshake") \
    X(IOTC_VOCAB_STATE, 4, "mqtt_connecting") \
    X(IOTC_VOCAB_STATE, 5, "connected") \
    X(IOTC_VOCAB_STATE, 6, "disconnecting") \
    X(IOTC_VOCAB_STATE, 7, "backoff") \
    X(IOTC_VOCAB_REASON, 0, "none") \
    X(IOTC_VOCAB_REASON, 1, "resolve") \
    X(IOTC_VOCAB_REASON, 2, "tcp") \
    X(IOTC_VOCAB_REASON, 3, "tls") \
    X(IOTC_VOCAB_REASON, 4, "tls_verify") \
    X(IOTC_VOCAB_REASON, 5, "tls_alert") \
    X(IOTC_VOCAB_REASON, 6, "identity") \
    X(IOTC_VOCAB_REASON, 7, "connack_refused") \
    X(IOTC_VOCAB_REASON, 8, "connack_timeout") \
    X(IOTC_VOCAB_REASON, 9, "lost") \
    X(IOTC_VOCAB_REASON, 10, "ping_timeout") \
    X(IOTC_VOCAB_REASON, 11, "server_disconnect") \
    X(IOTC_VOCAB_REASON, 12, "refused") \
    X(IOTC_VOCAB_REASON, 13, "app") \
    X(IOTC_VOCAB_DETAIL, 0, "none") \
    X(IOTC_VOCAB_DETAIL, 1, "timeout") \
    X(IOTC_VOCAB_DETAIL, 2, "error") \
    X(IOTC_VOCAB_DETAIL, 3, "start") \
    X(IOTC_VOCAB_DETAIL, 4, "socket") \
    X(IOTC_VOCAB_DETAIL, 5, "send") \
    X(IOTC_VOCAB_DETAIL, 6, "handshake") \
    X(IOTC_VOCAB_DETAIL, 7, "refused") \
    X(IOTC_VOCAB_DETAIL, 8, "pingresp") \
    X(IOTC_VOCAB_DETAIL, 9, "disconnect") \
    X(IOTC_VOCAB_DETAIL, 10, "puback_timeout") \
    X(IOTC_VOCAB_DETAIL, 11, "suback_timeout") \
    X(IOTC_VOCAB_DETAIL, 12, "unsuback_timeout") \
    X(IOTC_VOCAB_DETAIL, 13, "app") \
    X(IOTC_VOCAB_DETAIL, 14, "mqtt") \
    X(IOTC_VOCAB_OPERATION, 0, "publish") \
    X(IOTC_VOCAB_OPERATION, 1, "subscribe") \
    X(IOTC_VOCAB_OPERATION, 2, "unsubscribe") \
    X(IOTC_VOCAB_MQTT_STATUS, 0, "MQTTSuccess") \
    X(IOTC_VOCAB_MQTT_STATUS, 1, "MQTTBadParameter") \
    X(IOTC_VOCAB_MQTT_STATUS, 2, "MQTTNoMemory") \
    X(IOTC_VOCAB_MQTT_STATUS, 3, "MQTTSendFailed") \
    X(IOTC_VOCAB_MQTT_STATUS, 4, "MQTTRecvFailed") \
    X(IOTC_VOCAB_MQTT_STATUS, 5, "MQTTBadResponse") \
    X(IOTC_VOCAB_MQTT_STATUS, 6, "MQTTServerRefused") \
    X(IOTC_VOCAB_MQTT_STATUS, 7, "MQTTNoDataAvailable") \
    X(IOTC_VOCAB_MQTT_STATUS, 8, "MQTTIllegalState") \
    X(IOTC_VOCAB_MQTT_STATUS, 9, "MQTTStateCollision") \
    X(IOTC_VOCAB_MQTT_STATUS, 10, "MQTTKeepAliveTimeout") \
    X(IOTC_VOCAB_MQTT_STATUS, 11, "MQTTNeedMoreBytes") \
    X(IOTC_VOCAB_MQTT_STATUS, 12, "MQTTEndOfProperties") \
    X(IOTC_VOCAB_MQTT_STATUS, 13, "MQTTStatusConnected") \
    X(IOTC_VOCAB_MQTT_STATUS, 14, "MQTTStatusNotConnected") \
    X(IOTC_VOCAB_MQTT_STATUS, 15, "MQTTStatusDisconnectPending") \
    X(IOTC_VOCAB_MQTT_STATUS, 16, "MQTTPublishStoreFailed") \
    X(IOTC_VOCAB_MQTT_STATUS, 17, "MQTTPublishRetrieveFailed") \
    X(IOTC_VOCAB_MQTT_STATUS, 18, "MQTTEventCallbackFailed") \
    X(IOTC_VOCAB_ID_CHECK, 0, "ok") \
    X(IOTC_VOCAB_ID_CHECK, 1, "token_library") \
    X(IOTC_VOCAB_ID_CHECK, 2, "token") \
    X(IOTC_VOCAB_ID_CHECK, 3, "login") \
    X(IOTC_VOCAB_ID_CHECK, 4, "key") \
    X(IOTC_VOCAB_ID_CHECK, 5, "certificate") \
    X(IOTC_VOCAB_ID_CHECK, 6, "parse") \
    X(IOTC_VOCAB_ID_CHECK, 7, "key_type") \
    X(IOTC_VOCAB_ID_CHECK, 8, "key_mismatch") \
    X(IOTC_VOCAB_ID_CHECK, 9, "too_large") \
    X(IOTC_VOCAB_ID_CHECK, 10, "serial") \
    X(IOTC_VOCAB_ID_CHECK, 11, "client_id") \
    X(IOTC_VOCAB_ID_CHECK, 12, "crypto") \
    X(IOTC_VOCAB_REG_STATE, 0, "offline") \
    X(IOTC_VOCAB_REG_STATE, 1, "subscribing") \
    X(IOTC_VOCAB_REG_STATE, 2, "registering") \
    X(IOTC_VOCAB_REG_STATE, 3, "registered") \
    X(IOTC_VOCAB_REG_STATE, 4, "refused") \
    X(IOTC_VOCAB_REG_RESULT, 0, "stored") \
    X(IOTC_VOCAB_REG_RESULT, 1, "refused") \
    X(IOTC_VOCAB_REG_WHY, 0, "other_request") \
    X(IOTC_VOCAB_REG_WHY, 1, "repeated") \
    X(IOTC_VOCAB_REG_WHY, 2, "invalid") \
    X(IOTC_VOCAB_REG_WHY, 3, "too_large") \
    X(IOTC_VOCAB_REG_WHY, 4, "section") \
    X(IOTC_VOCAB_REG_WHY, 5, "random") \
    X(IOTC_VOCAB_REG_WHY, 6, "subscribe_refused") \
    X(IOTC_VOCAB_REG_WHY, 7, "not_registered") \
    X(IOTC_VOCAB_REG_WHY, 8, "config") \
    X(IOTC_VOCAB_REG_WHY, 9, "acks_full") \
    X(IOTC_VOCAB_CFG_RESULT, 0, "applied") \
    X(IOTC_VOCAB_CFG_RESULT, 1, "applied_next_connection") \
    X(IOTC_VOCAB_CFG_RESULT, 2, "refused")

#define IOTC_LOG_ENUM_(sym, num, ...) sym = num,
typedef enum { IOTC_LOG_EVENTS(IOTC_LOG_ENUM_) } iotc_log_id_t;
typedef enum { IOTC_LOG_KEYS(IOTC_LOG_ENUM_) } iotc_log_key_t;
typedef enum { IOTC_LOG_VOCABS(IOTC_LOG_ENUM_) } iotc_log_vocab_t;
typedef enum { IOTC_LOG_MODULES(IOTC_LOG_ENUM_) } iotc_log_module_t;
#undef IOTC_LOG_ENUM_

/* The detail of a failure: why an attempt or a connection ended. */
typedef enum {
    IOTC_DETAIL_NONE,
    IOTC_DETAIL_TIMEOUT,
    IOTC_DETAIL_ERROR,
    IOTC_DETAIL_START,
    IOTC_DETAIL_SOCKET,
    IOTC_DETAIL_SEND,
    IOTC_DETAIL_HANDSHAKE,
    IOTC_DETAIL_REFUSED,
    IOTC_DETAIL_PINGRESP,
    IOTC_DETAIL_DISCONNECT,
    IOTC_DETAIL_PUBACK_TIMEOUT,
    IOTC_DETAIL_SUBACK_TIMEOUT,
    IOTC_DETAIL_UNSUBACK_TIMEOUT,
    IOTC_DETAIL_APP,
    IOTC_DETAIL_MQTT    /* coreMQTT failed: the field status says how */
} iotc_detail_t;

/* What opening the identity found wrong (ID-12; architecture, section
 * 6.3), with the token's CK_RV or Mbed TLS's code in the field error. */
typedef enum {
    IOTC_ID_OK,
    IOTC_ID_TOKEN_LIBRARY,  /* the PAL has no PKCS#11 library, or it didn't start */
    IOTC_ID_TOKEN,          /* no token with the label */
    IOTC_ID_LOGIN,          /* no PIN for a token that needs one, or a wrong one */
    IOTC_ID_KEY,            /* no private key with the label */
    IOTC_ID_CERTIFICATE,    /* no IDevID with the label, or it can't be read */
    IOTC_ID_PARSE,          /* a certificate doesn't parse */
    IOTC_ID_KEY_TYPE,       /* a key this build doesn't support (ID-5) */
    IOTC_ID_KEY_MISMATCH,   /* the key doesn't match the IDevID, or can't sign */
    IOTC_ID_TOO_LARGE,      /* the Certificate message exceeds the send buffer (ID-12) */
    IOTC_ID_SERIAL,         /* no serialNumber in the subject, or not a topic level */
    IOTC_ID_CLIENT_ID,      /* the serialNumber is longer than the profile's client ID */
    IOTC_ID_CRYPTO          /* PSA didn't start */
} iotc_id_check_t;

/* Why the registration module ignored a message or failed (reg.ignored,
 * reg.failed). */
typedef enum {
    IOTC_REG_WHY_OTHER_REQUEST,     /* an acknowledgement of another request ID */
    IOTC_REG_WHY_REPEATED,          /* a second acknowledgement of this one */
    IOTC_REG_WHY_INVALID,           /* not an acknowledgement as the contract has it */
    IOTC_REG_WHY_TOO_LARGE,         /* the registration doesn't fit: section says where */
    IOTC_REG_WHY_SECTION,           /* a section's function failed */
    IOTC_REG_WHY_RANDOM,            /* no random bytes for the request ID */
    IOTC_REG_WHY_SUBSCRIBE_REFUSED, /* the server refused a subscription of the module's */
    IOTC_REG_WHY_NOT_REGISTERED,    /* a configuration domain before the acknowledgement */
    IOTC_REG_WHY_CONFIG,            /* iotc_reg_init()'s configuration */
    IOTC_REG_WHY_ACKS_FULL          /* a domain's acknowledgement found no room to wait */
} iotc_reg_why_t;

#endif /* IOTC_LOG_IDS_H */
