/*
 * The client: iotc_init(), iotc_step() and the calls any task may make
 * (api-design.md, sections 3 and 4). The connection's states are in
 * conn.c.
 */
#include <string.h>

#include "core.h"
#include "identity.h"
#include "iotc_time.h"
#include "transport.h"

/* The longest wait when no state has a deadline: the loop comes round at
 * least this often, so a watchdog fed from it never starves. */
#define IOTC_IDLE_WAIT_MS 60000U

/* coreMQTT reads its clock through a function without a context, and the
 * core's only clock is each step's now_ms (EVT-7). So coreMQTT gets the
 * step's time from here: every client in a program must be stepped from
 * the same task (api-design.md, section 12, decision 2). */
static uint32_t step_now_ms;

static uint32_t step_time(void)
{
    return step_now_ms;
}

static iotc_status_t check_config(const iotc_config_t *cfg, const iotc_profile_t *profile)
{
    if (cfg->host == NULL || cfg->host[0] == '\0' || cfg->port == 0U) {
        return IOTC_E_ARG;
    }
    /* The client ID, if given: MQTT's limit, or the profile's (MQTT-10).
     * NULL is the IDevID's serialNumber, checked when the identity opens
     * (ID-10). */
    if (cfg->client_id != NULL && (cfg->client_id[0] == '\0' || strlen(cfg->client_id) > UINT16_MAX ||
                                   strlen(cfg->client_id) > profile->client_id_max)) {
        return IOTC_E_ARG;
    }
    if (cfg->backoff.base_ms > cfg->backoff.max_ms) {
        return IOTC_E_ARG;
    }
    /* The will, as a publish of its own: a topic the device may publish
     * to, QoS 0 or 1, a payload within the profile's (MQTT-9, MQTT-10). */
    if (cfg->will != NULL) {
        const iotc_will_t *w = cfg->will;

        if (w->topic == NULL || !iotc_topic_name_ok(profile, w->topic, strlen(w->topic)) || w->qos > 1U ||
            (w->payload == NULL && w->payload_len != 0U)) {
            return IOTC_E_ARG;
        }
        if (w->payload_len > profile->payload_max || w->payload_len > UINT16_MAX) {
            return IOTC_E_TOO_LARGE;
        }
    }
    /* Deadlines must stay within 2^31 ms of now (iotc_time.h). */
    if (cfg->backoff.max_ms > INT32_MAX || cfg->backoff.stable_ms > INT32_MAX) {
        return IOTC_E_ARG;
    }
    /* Within a day, and the largest limit not under the first (CONN-10). */
    if (cfg->backoff.refused_ms > IOTC_REFUSED_CAP_MS || cfg->backoff.refused_max_ms > IOTC_REFUSED_CAP_MS ||
        (cfg->backoff.refused_max_ms != 0U &&
         cfg->backoff.refused_max_ms < (cfg->backoff.refused_ms != 0U ? cfg->backoff.refused_ms : IOTC_REFUSED_DELAY_MS))) {
        return IOTC_E_ARG;
    }
    return IOTC_OK;
}

#if IOTC_REFUSED_DELAY_MS > 86400000 || IOTC_REFUSED_MAX_MS > 86400000
#error "the refused delay's defaults are at most IOTC_REFUSED_CAP_MS, a day (CONN-10)"
#endif

/* The will in CONNECT (MQTT-9). The CONNECT with it must fit the buffer
 * it is built in and the send queue, or no connection could start: that
 * fails here, IOTC_E_TOO_LARGE, not at every connection (as ID-12). */
static iotc_status_t will_init(iotc_t *c)
{
    const iotc_will_t *w = c->cfg.will;
#if IOTC_MQTT_V311
    size_t remaining = 0;
    size_t size = 0;
#else
    uint32_t remaining = 0;
    uint32_t size = 0;
#endif
    MQTTStatus_t status;

    memset(&c->will_info, 0, sizeof(c->will_info));
    c->will_info.qos = w->qos == 1U ? MQTTQoS1 : MQTTQoS0;
    c->will_info.retain = w->retain;
    c->will_info.pTopicName = w->topic;
    c->will_info.topicNameLength = (uint16_t)strlen(w->topic);
    c->will_info.pPayload = w->payload;
    c->will_info.payloadLength = w->payload_len;
    c->will = &c->will_info;
#if IOTC_MQTT_V311
    status = MQTT_GetConnectPacketSize(&c->connect_info, c->will, &remaining, &size);
#else
    status = MQTT_GetConnectPacketSize(&c->connect_info, c->will, &c->connect_props, NULL, &remaining, &size);
#endif
    if (status != MQTTSuccess) {
        return IOTC_E_ARG;
    }
    return size > sizeof(c->buffer) || size > IOTC_TX_QUEUE ? IOTC_E_TOO_LARGE : IOTC_OK;
}

#if !IOTC_MQTT_V311
/* MQTT 5's CONNECT properties. */
static MQTTStatus_t connect_properties(iotc_t *c)
{
    MQTTStatus_t status = MQTTPropertyBuilder_Init(&c->connect_props, c->connect_props_buf,
                                                   sizeof(c->connect_props_buf));
    /* The largest packet the client takes: the server drops a larger
     * message instead of sending it (MQTT-8). */
    if (status == MQTTSuccess) {
        status = MQTTPropAdd_MaxPacketSize(&c->connect_props, IOTC_MQTT_BUFFER, NULL);
    }
    /* coreMQTT 5.0.2 takes a missing Request Problem Information as 0, not
     * 1 as MQTT 5 says (3.1.2.11.7), when CONNECT has other properties. It
     * then refuses any acknowledgement with properties, even an empty list,
     * and drops the connection. So it is set (spike). */
    if (status == MQTTSuccess) {
        status = MQTTPropAdd_RequestProbInfo(&c->connect_props, true, NULL);
    }
    /* A persistent session needs an expiry, or it ends with the connection
     * (MQTT-7). */
    if (status == MQTTSuccess && c->cfg.session_expiry_s != 0U) {
        status = MQTTPropAdd_SessionExpiry(&c->connect_props, c->cfg.session_expiry_s, NULL);
    }
    return status;
}
#endif

iotc_status_t iotc_init(iotc_t *c, const iotc_config_t *cfg, iotc_pal_t *pal)
{
    TransportInterface_t transport;
    MQTTFixedBuffer_t buffer;
    const iotc_profile_t *profile;
    iotc_status_t status;

    if (c == NULL || cfg == NULL || pal == NULL) {
        return IOTC_E_ARG;
    }
    profile = cfg->profile != NULL ? cfg->profile : iotc_profile_generic();
    status = check_config(cfg, profile);
    if (status != IOTC_OK) {
        return status;
    }
    memset(c, 0, sizeof(*c));
    c->pal = pal;
    c->cfg = *cfg;
    c->cfg.profile = profile;
    /* The keep-alive the server will use, so the pings match it (CONN-2). */
    if (c->cfg.keep_alive_s > profile->keep_alive_max || (c->cfg.keep_alive_s == 0U && profile->keep_alive_min != 0U)) {
        c->cfg.keep_alive_s = profile->keep_alive_max;
    } else if (c->cfg.keep_alive_s < profile->keep_alive_min) {
        c->cfg.keep_alive_s = profile->keep_alive_min;
    }
    if (c->cfg.backoff.max_ms == 0U) {
        c->cfg.backoff.max_ms = IOTC_BACKOFF_MAX_MS;
    }
    if (c->cfg.backoff.base_ms == 0U) {
        c->cfg.backoff.base_ms = c->cfg.backoff.max_ms < IOTC_BACKOFF_BASE_MS ? c->cfg.backoff.max_ms
                                                                              : IOTC_BACKOFF_BASE_MS;
    }
    if (c->cfg.backoff.stable_ms == 0U) {
        c->cfg.backoff.stable_ms = IOTC_BACKOFF_STABLE_MS;
    }
    if (c->cfg.backoff.refused_ms == 0U) {
        c->cfg.backoff.refused_ms = IOTC_REFUSED_DELAY_MS;
    }
    if (c->cfg.backoff.refused_max_ms == 0U) {
        c->cfg.backoff.refused_max_ms = c->cfg.backoff.refused_ms > IOTC_REFUSED_MAX_MS ? c->cfg.backoff.refused_ms
                                                                                        : IOTC_REFUSED_MAX_MS;
    }
    c->backoff_limit = c->cfg.backoff.base_ms;
    iotc_limit_init(c);
    for (size_t i = 0; i < IOTC_LOG_MODULE_SLOTS; i++) {
        c->log_level[i] = (int8_t)IOTC_LOG_LEVEL;
    }

    /* The log's first event: which contract decodes the rest (LOG-2). */
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[1] = {
            IOTC_F_U32(IOTC_KEY_VERSION, IOTC_LOG_CONTRACT_VERSION),
        };

        iotc_log(c, IOTC_LOG_INFO, IOTC_LOG_CONTRACT, f, 1);
    }

    /* A certificate chain that can't work fails here, not at every
     * connection (ID-12). */
    status = iotc_identity_open(c);
    if (status != IOTC_OK) {
        return status;
    }
    if (c->cfg.client_id == NULL) {
        c->cfg.client_id = c->serial;
    }

    status = iotc_transport_init(&c->net, pal, &c->cfg);
    if (status != IOTC_OK) {
        return status;
    }
    memset(&transport, 0, sizeof(transport));
    transport.recv = iotc_mqtt_recv;
    transport.send = iotc_mqtt_send;
    transport.writev = iotc_mqtt_writev;
    transport.pNetworkContext = &c->net;
    buffer.pBuffer = c->buffer;
    buffer.size = sizeof(c->buffer);
    if (MQTT_Init(&c->mqtt, &transport, step_time, iotc_session_on_packet, &buffer) != MQTTSuccess ||
#if IOTC_MQTT_V311   /* MQTT 3.1.1 has no properties to send */
        MQTT_InitStatefulQoS(&c->mqtt, c->outgoing, IOTC_QOS1_PLACES, c->incoming, IOTC_QOS1_SLOTS) !=
            MQTTSuccess) {
#else
        MQTT_InitStatefulQoS(&c->mqtt, c->outgoing, IOTC_QOS1_PLACES, c->incoming, IOTC_QOS1_SLOTS,
                             NULL, 0) != MQTTSuccess ||
        connect_properties(c) != MQTTSuccess) {
#endif
        return IOTC_E_INTERNAL;
    }
    c->connect_info.cleanSession = cfg->clean_session;
    c->connect_info.keepAliveSeconds = c->cfg.keep_alive_s;
    c->connect_info.pClientIdentifier = c->cfg.client_id;
    c->connect_info.clientIdentifierLength = (uint16_t)strlen(c->cfg.client_id);
    if (c->cfg.will != NULL) {
        status = will_init(c);
        if (status != IOTC_OK) {
            return status;
        }
    }

    c->state = IOTC_IDLE;
    c->now_ms = pal_now_ms(pal);
    c->entered_ms = c->now_ms;
    return IOTC_OK;
}

iotc_status_t iotc_connect(iotc_t *c)
{
    if (c == NULL) {
        return IOTC_E_ARG;
    }
    /* A request for a state, not a command: it can't fail for a full
     * queue (queue.c). */
    pal_lock(c->pal);
    c->want_connected = true;
    pal_unlock(c->pal);
    pal_wake(c->pal);
    return IOTC_OK;
}

iotc_status_t iotc_disconnect(iotc_t *c)
{
    if (c == NULL) {
        return IOTC_E_ARG;
    }
    pal_lock(c->pal);
    c->want_connected = false;
    pal_unlock(c->pal);
    pal_wake(c->pal);
    return IOTC_OK;
}

iotc_status_t iotc_step(iotc_t *c, uint32_t now_ms, uint32_t *next_ms)
{
    bool want;
    uint32_t deadline;
    uint32_t started;
    uint32_t took_us;

    if (c == NULL || next_ms == NULL) {
        return IOTC_E_ARG;
    }
    started = pal_now_ms(c->pal);   /* now_ms may be the application's, taken earlier */
    step_now_ms = now_ms;
    c->now_ms = now_ms;
    c->more_work = false;
    c->stats.steps++;

    pal_lock(c->pal);
    want = c->want_connected;
    pal_unlock(c->pal);
    if (want && c->state == IOTC_IDLE) {
        iotc_conn_start(c);
    } else {
        if (!want) {
            iotc_conn_disconnect(c);
        }
        iotc_conn_step(c);
    }
    iotc_session_commands(c);

    *next_ms = now_ms + IOTC_IDLE_WAIT_MS;
    if (iotc_limit_step(c, &deadline)) {   /* before the modules: the health report tells of it */
        *next_ms = iotc_time_earlier(deadline, *next_ms);
    }
    if (iotc_modules_step(c, &deadline)) {
        *next_ms = iotc_time_earlier(deadline, *next_ms);
    }
    if (c->more_work) {
        *next_ms = now_ms;
    } else if (iotc_conn_deadline(c, &deadline)) {
        *next_ms = iotc_time_earlier(deadline, *next_ms);
    }

    /* EVT-8: to the PAL clock's millisecond, the most uint32_t holds. */
    took_us = pal_now_ms(c->pal) - started;
    took_us = took_us > UINT32_MAX / 1000U ? UINT32_MAX : took_us * 1000U;
    c->stats.last_step_us = took_us;
    if (took_us > c->stats.longest_step_us) {
        c->stats.longest_step_us = took_us;
    }
    if (took_us > c->peaks.longest_step_us) {
        c->peaks.longest_step_us = took_us;
    }
    return IOTC_OK;
}

unsigned int iotc_wait_for(const iotc_t *c)
{
    switch (c->state) {
    case IOTC_TCP_CONNECTING:
        return IOTC_WAIT_WRITE;
    case IOTC_TLS_HANDSHAKE:
    case IOTC_MQTT_CONNECTING:
    case IOTC_CONNECTED:
    case IOTC_DISCONNECTING:
        return IOTC_WAIT_READ | (iotc_transport_tx_pending(&c->net) ? IOTC_WAIT_WRITE : 0U);
    case IOTC_IDLE:
    case IOTC_RESOLVING:
    case IOTC_BACKOFF:
        break;
    }
    return 0;
}

iotc_conn_state_t iotc_state(const iotc_t *c)
{
    return c->state;
}

void iotc_stats(const iotc_t *c, iotc_stats_t *out)
{
    *out = c->stats;
    if (c->state == IOTC_CONNECTED || c->state == IOTC_DISCONNECTING) {
        out->connected_s += (c->connected_ms + (c->now_ms - c->up_ms)) / 1000U;   /* the connection now */
    }
}

void iotc_peaks_take(iotc_t *c, iotc_peaks_t *out)
{
    *out = c->peaks;
    memset(&c->peaks, 0, sizeof(c->peaks));
}

const char *iotc_serial(const iotc_t *c)
{
    return c != NULL ? c->serial : "";
}
