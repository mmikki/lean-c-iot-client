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
    X(IOTC_LOG_MODULE_REG, 3, "reg") \
    X(IOTC_LOG_MODULE_FWD, 4, "fwd") \
    X(IOTC_LOG_MODULE_PAL, 5, "pal") \
    X(IOTC_LOG_MODULE_RECON, 6, "recon") \
    X(IOTC_LOG_MODULE_HEALTH, 7, "health")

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
    X(IOTC_LOG_MQTT_RESUBSCRIBED, 0x010D, "mqtt.resubscribed") \
    X(IOTC_LOG_MQTT_GATED, 0x010E, "mqtt.gated") \
    X(IOTC_LOG_MQTT_SERVER_REFERENCE, 0x010F, "mqtt.server_reference") \
    X(IOTC_LOG_MQTT_OVER_LIMIT, 0x0110, "mqtt.over_limit") \
    X(IOTC_LOG_MQTT_WITHIN_LIMIT, 0x0111, "mqtt.within_limit") \
    X(IOTC_LOG_IDENTITY_OPENED, 0x0201, "identity.opened") \
    X(IOTC_LOG_IDENTITY_FAILED, 0x0202, "identity.failed") \
    X(IOTC_LOG_REG_STATE, 0x0301, "reg.state") \
    X(IOTC_LOG_REG_SENT, 0x0302, "reg.sent") \
    X(IOTC_LOG_REG_ACK, 0x0303, "reg.ack") \
    X(IOTC_LOG_REG_IGNORED, 0x0304, "reg.ignored") \
    X(IOTC_LOG_REG_FAILED, 0x0305, "reg.failed") \
    X(IOTC_LOG_CFG_HANDLED, 0x0306, "cfg.handled") \
    X(IOTC_LOG_CFG_RESTORED, 0x0307, "cfg.restored") \
    X(IOTC_LOG_CFG_STORE_FAILED, 0x0308, "cfg.store_failed") \
    X(IOTC_LOG_FWD_STARTED, 0x0401, "fwd.started") \
    X(IOTC_LOG_FWD_FAILED, 0x0402, "fwd.failed") \
    X(IOTC_LOG_FWD_RULES, 0x0403, "fwd.rules") \
    X(IOTC_LOG_FWD_LOCAL, 0x0404, "fwd.local") \
    X(IOTC_LOG_FWD_SESSION_LOST, 0x0405, "fwd.session_lost") \
    X(IOTC_LOG_FWD_STALL, 0x0406, "fwd.stall") \
    X(IOTC_LOG_FWD_DROPPED, 0x0407, "fwd.dropped") \
    X(IOTC_LOG_FWD_WINDOW, 0x0408, "fwd.window") \
    X(IOTC_LOG_FWD_CLOUD_LIMITS, 0x0409, "fwd.cloud_limits") \
    X(IOTC_LOG_FWD_OVER_SERVER, 0x040A, "fwd.over_server") \
    X(IOTC_LOG_FWD_TOO_LARGE, 0x040B, "fwd.too_large") \
    X(IOTC_LOG_PROXY_REPLY, 0x0501, "proxy.reply") \
    X(IOTC_LOG_SOCK_SEND_ERROR, 0x0502, "sock.send_error") \
    X(IOTC_LOG_SOCK_RECV_ERROR, 0x0503, "sock.recv_error") \
    X(IOTC_LOG_STORE_FORMATTED, 0x0504, "store.formatted") \
    X(IOTC_LOG_STORE_FAILED, 0x0505, "store.failed") \
    X(IOTC_LOG_RECON_STARTED, 0x0601, "recon.started") \
    X(IOTC_LOG_RECON_FAILED, 0x0602, "recon.failed") \
    X(IOTC_LOG_RECON_STATE, 0x0603, "recon.state") \
    X(IOTC_LOG_RECON_RECEIVED, 0x0604, "recon.received") \
    X(IOTC_LOG_RECON_SENT, 0x0605, "recon.sent") \
    X(IOTC_LOG_RECON_APPLIED, 0x0606, "recon.applied") \
    X(IOTC_LOG_RECON_REFUSED, 0x0607, "recon.refused") \
    X(IOTC_LOG_RECON_IGNORED, 0x0608, "recon.ignored") \
    X(IOTC_LOG_RECON_EDIT, 0x0609, "recon.edit") \
    X(IOTC_LOG_RECON_FALLBACK, 0x060A, "recon.fallback") \
    X(IOTC_LOG_HEALTH_SENT, 0x0701, "health.sent") \
    X(IOTC_LOG_HEALTH_FAILED, 0x0702, "health.failed") \
    X(IOTC_LOG_HEALTH_LEFT_OUT, 0x0703, "health.left_out")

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
    X(IOTC_VOCAB_CFG_RESULT, 10, "cfg_result") \
    X(IOTC_VOCAB_FWD_WHY, 11, "fwd_why") \
    X(IOTC_VOCAB_LOCAL_STATE, 12, "local_state") \
    X(IOTC_VOCAB_LOCAL_WHY, 13, "local_why") \
    X(IOTC_VOCAB_STALL_CAUSE, 14, "stall_cause") \
    X(IOTC_VOCAB_FWD_DIR, 15, "fwd_dir") \
    X(IOTC_VOCAB_FWD_DROP, 16, "fwd_drop") \
    X(IOTC_VOCAB_RECON_STATE, 17, "recon_state") \
    X(IOTC_VOCAB_RECON_MSG, 18, "recon_msg") \
    X(IOTC_VOCAB_RECON_WHY, 19, "recon_why") \
    X(IOTC_VOCAB_RECON_RESULT, 20, "recon_result") \
    X(IOTC_VOCAB_RECON_FALLBACK, 21, "recon_fallback") \
    X(IOTC_VOCAB_HEALTH_WHY, 22, "health_why")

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
    X(IOTC_KEY_CFG_RESULT, 30, "cfg_result", IOTC_VOCAB_CFG_RESULT) \
    X(IOTC_KEY_WINDOW, 31, "window", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_RULES, 32, "rules", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_RULE_SET, 33, "rule_set", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_RULE, 34, "rule", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_FWD_WHY, 35, "fwd_why", IOTC_VOCAB_FWD_WHY) \
    X(IOTC_KEY_LOCAL_STATE, 36, "local_state", IOTC_VOCAB_LOCAL_STATE) \
    X(IOTC_KEY_LOCAL_WHY, 37, "local_why", IOTC_VOCAB_LOCAL_WHY) \
    X(IOTC_KEY_CAUSE, 38, "cause", IOTC_VOCAB_STALL_CAUSE) \
    X(IOTC_KEY_HELD, 39, "held", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_DIR, 40, "dir", IOTC_VOCAB_FWD_DIR) \
    X(IOTC_KEY_FWD_DROP, 41, "fwd_drop", IOTC_VOCAB_FWD_DROP) \
    X(IOTC_KEY_HTTP_STATUS, 42, "http_status", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_DOMAINS, 43, "domains", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_BLOCK, 44, "block", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_RECON_STATE, 45, "recon_state", IOTC_VOCAB_RECON_STATE) \
    X(IOTC_KEY_MSG, 46, "msg", IOTC_VOCAB_RECON_MSG) \
    X(IOTC_KEY_SCHEMA, 47, "schema", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_RECON_WHY, 48, "recon_why", IOTC_VOCAB_RECON_WHY) \
    X(IOTC_KEY_RECON_RESULT, 49, "recon_result", IOTC_VOCAB_RECON_RESULT) \
    X(IOTC_KEY_QUEUED, 50, "queued", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_DAMAGED, 51, "damaged", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_MAX_QOS, 52, "max_qos", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_RETAIN, 53, "retain", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_SUBS, 54, "subs", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_REFUSALS, 55, "refusals", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_FALLBACK, 56, "fallback", IOTC_VOCAB_RECON_FALLBACK) \
    X(IOTC_KEY_REJECTED, 57, "rejected", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_QOS, 58, "qos", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_FAILURES, 59, "failures", IOTC_VOCAB_NONE) \
    X(IOTC_KEY_LAST_CAUSE, 60, "last_cause", IOTC_VOCAB_STALL_CAUSE) \
    X(IOTC_KEY_HEALTH_WHY, 61, "health_why", IOTC_VOCAB_HEALTH_WHY) \
    X(IOTC_KEY_COUNT, 62, "count", IOTC_VOCAB_NONE)

/* The values' names, as X(VOCABULARY, value, "name"). STATE, REASON and
 * OPERATION follow iotc_conn_state_t, iotc_reason_t and iotc_operation_t;
 * DETAIL and ID_CHECK iotc_detail_t and iotc_id_check_t below;
 * MQTT_STATUS follows coreMQTT 5.0.2's MQTTStatus_t; REG_STATE
 * iotc_reg_state_t, CFG_RESULT iotc_cfg_result_t, and REG_WHY
 * iotc_reg_why_t below; the FWD_ and LOCAL_ ones and STALL_CAUSE follow
 * iotc_fwd.h's enums. The unit tests check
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
    X(IOTC_VOCAB_REASON, 14, "tls_refused") \
    X(IOTC_VOCAB_REASON, 15, "tls_memory") \
    X(IOTC_VOCAB_REASON, 16, "tls_record") \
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
    X(IOTC_VOCAB_DETAIL, 15, "early_close") \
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
    X(IOTC_VOCAB_REG_STATE, 5, "held") \
    X(IOTC_VOCAB_REG_RESULT, 0, "stored") \
    X(IOTC_VOCAB_REG_RESULT, 1, "refused") \
    X(IOTC_VOCAB_REG_RESULT, 2, "hold") \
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
    X(IOTC_VOCAB_REG_WHY, 10, "crc") \
    X(IOTC_VOCAB_REG_WHY, 11, "no_wildcards") \
    X(IOTC_VOCAB_REG_WHY, 12, "server_too_small") \
    X(IOTC_VOCAB_REG_WHY, 13, "not_allowed") \
    X(IOTC_VOCAB_CFG_RESULT, 0, "applied") \
    X(IOTC_VOCAB_CFG_RESULT, 1, "applied_next_connection") \
    X(IOTC_VOCAB_CFG_RESULT, 2, "refused") \
    X(IOTC_VOCAB_FWD_WHY, 0, "invalid") \
    X(IOTC_VOCAB_FWD_WHY, 1, "filter") \
    X(IOTC_VOCAB_FWD_WHY, 2, "template") \
    X(IOTC_VOCAB_FWD_WHY, 3, "placeholder") \
    X(IOTC_VOCAB_FWD_WHY, 4, "overlap") \
    X(IOTC_VOCAB_FWD_WHY, 5, "too_long") \
    X(IOTC_VOCAB_FWD_WHY, 6, "too_many") \
    X(IOTC_VOCAB_FWD_WHY, 7, "duplicate") \
    X(IOTC_VOCAB_FWD_WHY, 8, "namespace") \
    X(IOTC_VOCAB_FWD_WHY, 9, "window") \
    X(IOTC_VOCAB_FWD_WHY, 10, "memory") \
    X(IOTC_VOCAB_FWD_WHY, 11, "message_size") \
    X(IOTC_VOCAB_FWD_WHY, 12, "build") \
    X(IOTC_VOCAB_FWD_WHY, 13, "publish_limit") \
    X(IOTC_VOCAB_LOCAL_STATE, 0, "idle") \
    X(IOTC_VOCAB_LOCAL_STATE, 1, "connecting") \
    X(IOTC_VOCAB_LOCAL_STATE, 2, "subscribing") \
    X(IOTC_VOCAB_LOCAL_STATE, 3, "ready") \
    X(IOTC_VOCAB_LOCAL_WHY, 0, "none") \
    X(IOTC_VOCAB_LOCAL_WHY, 1, "closed") \
    X(IOTC_VOCAB_LOCAL_WHY, 2, "socket") \
    X(IOTC_VOCAB_LOCAL_WHY, 3, "protocol") \
    X(IOTC_VOCAB_LOCAL_WHY, 4, "refused") \
    X(IOTC_VOCAB_LOCAL_WHY, 5, "too_large") \
    X(IOTC_VOCAB_LOCAL_WHY, 6, "overrun") \
    X(IOTC_VOCAB_LOCAL_WHY, 7, "timeout") \
    X(IOTC_VOCAB_LOCAL_WHY, 8, "server") \
    X(IOTC_VOCAB_LOCAL_WHY, 9, "limits") \
    X(IOTC_VOCAB_STALL_CAUSE, 0, "slots_full") \
    X(IOTC_VOCAB_STALL_CAUSE, 1, "gated") \
    X(IOTC_VOCAB_STALL_CAUSE, 2, "disconnected") \
    X(IOTC_VOCAB_STALL_CAUSE, 3, "rate") \
    X(IOTC_VOCAB_STALL_CAUSE, 4, "qos") \
    X(IOTC_VOCAB_FWD_DIR, 0, "up") \
    X(IOTC_VOCAB_FWD_DIR, 1, "down") \
    X(IOTC_VOCAB_FWD_DROP, 0, "qos0_stall") \
    X(IOTC_VOCAB_FWD_DROP, 1, "buffer_full") \
    X(IOTC_VOCAB_FWD_DROP, 2, "no_rule") \
    X(IOTC_VOCAB_FWD_DROP, 3, "bad_target") \
    X(IOTC_VOCAB_FWD_DROP, 4, "too_large") \
    X(IOTC_VOCAB_FWD_DROP, 5, "refused") \
    X(IOTC_VOCAB_FWD_DROP, 6, "expired") \
    X(IOTC_VOCAB_RECON_STATE, 0, "offline") \
    X(IOTC_VOCAB_RECON_STATE, 1, "subscribing") \
    X(IOTC_VOCAB_RECON_STATE, 2, "online") \
    X(IOTC_VOCAB_RECON_MSG, 0, "state") \
    X(IOTC_VOCAB_RECON_MSG, 1, "state_ack") \
    X(IOTC_VOCAB_RECON_MSG, 2, "audit") \
    X(IOTC_VOCAB_RECON_MSG, 3, "audit_ack") \
    X(IOTC_VOCAB_RECON_MSG, 4, "change") \
    X(IOTC_VOCAB_RECON_MSG, 5, "fetch") \
    X(IOTC_VOCAB_RECON_MSG, 6, "content") \
    X(IOTC_VOCAB_RECON_WHY, 0, "config") \
    X(IOTC_VOCAB_RECON_WHY, 1, "too_large") \
    X(IOTC_VOCAB_RECON_WHY, 2, "storage") \
    X(IOTC_VOCAB_RECON_WHY, 3, "initial") \
    X(IOTC_VOCAB_RECON_WHY, 4, "not_online") \
    X(IOTC_VOCAB_RECON_WHY, 5, "type") \
    X(IOTC_VOCAB_RECON_WHY, 6, "invalid") \
    X(IOTC_VOCAB_RECON_WHY, 7, "app") \
    X(IOTC_VOCAB_RECON_WHY, 8, "no_domain") \
    X(IOTC_VOCAB_RECON_WHY, 9, "no_wildcards") \
    X(IOTC_VOCAB_RECON_WHY, 10, "server_too_small") \
    X(IOTC_VOCAB_RECON_WHY, 11, "not_allowed") \
    X(IOTC_VOCAB_RECON_WHY, 12, "too_often") \
    X(IOTC_VOCAB_RECON_RESULT, 0, "ok") \
    X(IOTC_VOCAB_RECON_RESULT, 1, "not_allowed") \
    X(IOTC_VOCAB_RECON_RESULT, 2, "clock") \
    X(IOTC_VOCAB_RECON_RESULT, 3, "domain") \
    X(IOTC_VOCAB_RECON_RESULT, 4, "signature") \
    X(IOTC_VOCAB_RECON_RESULT, 5, "device") \
    X(IOTC_VOCAB_RECON_RESULT, 6, "expired") \
    X(IOTC_VOCAB_RECON_RESULT, 7, "licence_id") \
    X(IOTC_VOCAB_RECON_RESULT, 8, "invalid") \
    X(IOTC_VOCAB_RECON_RESULT, 9, "full") \
    X(IOTC_VOCAB_RECON_RESULT, 10, "storage") \
    X(IOTC_VOCAB_RECON_FALLBACK, 0, "none") \
    X(IOTC_VOCAB_RECON_FALLBACK, 1, "before") \
    X(IOTC_VOCAB_RECON_FALLBACK, 2, "initial") \
    X(IOTC_VOCAB_HEALTH_WHY, 0, "start") \
    X(IOTC_VOCAB_HEALTH_WHY, 1, "regular") \
    X(IOTC_VOCAB_HEALTH_WHY, 2, "problem") \
    X(IOTC_VOCAB_HEALTH_WHY, 3, "again") \
    X(IOTC_VOCAB_HEALTH_WHY, 4, "refused") \
    X(IOTC_VOCAB_HEALTH_WHY, 5, "unanswered") \
    X(IOTC_VOCAB_HEALTH_WHY, 6, "no_qos1") \
    X(IOTC_VOCAB_HEALTH_WHY, 7, "too_large")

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
    IOTC_DETAIL_MQTT,   /* coreMQTT failed: the field status says how */
    IOTC_DETAIL_EARLY_CLOSE   /* MQTT 3.1.1: closed soon after CONNACK, again: refused (R-17) */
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
    IOTC_REG_WHY_ACKS_FULL,         /* a domain's acknowledgement found no room to wait */
    IOTC_REG_WHY_CRC,               /* a stored domain's record is damaged (CFG-6) */
    IOTC_REG_WHY_NO_WILDCARDS,      /* the server takes no wildcard subscriptions: none on this connection */
    IOTC_REG_WHY_SERVER_TOO_SMALL,  /* the server's Maximum Packet Size is below the registration: none on this connection */
    IOTC_REG_WHY_NOT_ALLOWED        /* the server's CONNACK doesn't allow a subscription: none on this connection */
} iotc_reg_why_t;

/* Why a health report goes (health.sent), or didn't arrive (health.failed). */
typedef enum {
    IOTC_HEALTH_WHY_START,          /* the first since the device's start */
    IOTC_HEALTH_WHY_REGULAR,        /* its interval has passed */
    IOTC_HEALTH_WHY_PROBLEM,        /* a problem began or ended */
    IOTC_HEALTH_WHY_AGAIN,          /* the last one didn't arrive */
    IOTC_HEALTH_WHY_REFUSED,        /* by the server's PUBACK */
    IOTC_HEALTH_WHY_UNANSWERED,     /* the connection ended before the PUBACK */
    IOTC_HEALTH_WHY_NO_QOS1,        /* the server takes no QoS 1: none on this connection */
    IOTC_HEALTH_WHY_TOO_LARGE       /* over the server's or the profile's limit */
} iotc_health_why_t;

/* Why the reconciliation module failed to start or ignored a message
 * (recon.failed, recon.ignored). */
typedef enum {
    IOTC_RECON_WHY_CONFIG,      /* iotc_recon_init()'s configuration */
    IOTC_RECON_WHY_TOO_LARGE,   /* a topic or a limit doesn't fit the client (RCN-5) */
    IOTC_RECON_WHY_STORAGE,     /* storage refused the start's writes */
    IOTC_RECON_WHY_INITIAL,     /* an initial content the application finds invalid */
    IOTC_RECON_WHY_NOT_ONLINE,  /* a message before the full report: the cloud sends again */
    IOTC_RECON_WHY_TYPE,        /* a message type this firmware doesn't know */
    IOTC_RECON_WHY_INVALID,     /* not deterministic CBOR of the subset (RCN-3) */
    IOTC_RECON_WHY_APP,         /* a content the application finds invalid */
    IOTC_RECON_WHY_NO_DOMAIN,   /* a domain the firmware no longer has (RCN-13) */
    IOTC_RECON_WHY_NO_WILDCARDS,    /* the server takes no wildcard subscriptions: none on this connection */
    IOTC_RECON_WHY_SERVER_TOO_SMALL, /* the server's Maximum Packet Size is below a message: said once a connection */
    IOTC_RECON_WHY_NOT_ALLOWED,      /* the server's CONNACK doesn't allow the subscription: none on this connection */
    IOTC_RECON_WHY_TOO_OFTEN         /* more changes than a domain takes (CMD-4): the cloud sends it again */
} iotc_recon_why_t;

#endif /* IOTC_LOG_IDS_H */
