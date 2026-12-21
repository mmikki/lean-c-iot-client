#include "fake_broker.h"

#include <string.h>

/* MQTT 5, or MQTT 3.1.1 in the IOTC_MQTT_V311 build: 3.1.1's packets are 5's
 * without properties, reason codes or Reason Strings, except as below. */
#define V5 (!IOTC_MQTT_V311)

#if IOTC_MQTT_V311
/* A CONNACK return code for MQTT 5's reason code (MQTT 3.1.1, 3.2.2.3). */
static uint8_t connack_v311(uint8_t reason_code)
{
    switch (reason_code) {
    case 0x00: return 0;
    case 0x84: return 1;   /* unacceptable protocol version */
    case 0x85: return 2;   /* identifier rejected */
    case 0x86: return 4;   /* bad user name or password */
    case 0x87: return 5;   /* not authorized */
    default: return 3;     /* server unavailable */
    }
}
#endif

size_t fake_broker_connack_bytes(uint8_t *buf, size_t cap, bool session_present, uint8_t reason_code,
                                 uint32_t max_packet)
{
#if IOTC_MQTT_V311
    (void)max_packet;   /* MQTT 5's */
    if (cap < 4U) {
        return 0;
    }
    buf[0] = 0x20;                              /* CONNACK */
    buf[1] = 2;                                 /* remaining length */
    buf[2] = session_present ? 0x01U : 0x00U;   /* acknowledge flags */
    buf[3] = connack_v311(reason_code);
    return 4;
#else
    uint8_t props[5];
    size_t n_props = 0;
    size_t n = 0;

    if (max_packet != 0U) {
        props[n_props++] = 0x27;   /* Maximum Packet Size */
        props[n_props++] = (uint8_t)(max_packet >> 24);
        props[n_props++] = (uint8_t)(max_packet >> 16);
        props[n_props++] = (uint8_t)(max_packet >> 8);
        props[n_props++] = (uint8_t)max_packet;
    }
    if (cap < 5U + n_props) {
        return 0;
    }
    buf[n++] = 0x20;                              /* CONNACK */
    buf[n++] = (uint8_t)(3U + n_props);           /* remaining length, < 128 here */
    buf[n++] = session_present ? 0x01U : 0x00U;   /* acknowledge flags */
    buf[n++] = reason_code;
    buf[n++] = (uint8_t)n_props;                  /* property length */
    memcpy(&buf[n], props, n_props);
    return n + n_props;
#endif
}

void fake_broker_connack(iotc_pal_t *p, bool session_present, uint8_t reason_code, uint32_t max_packet)
{
    uint8_t buf[16];
    size_t n = fake_broker_connack_bytes(buf, sizeof(buf), session_present, reason_code, max_packet);

    fake_pal_server_sends(p, buf, n);
}

/* A Variable Byte Integer (MQTT 5, 1.5.5). */
static bool varint(const uint8_t *b, size_t len, size_t *pos, uint32_t *out)
{
    uint32_t value = 0;
    uint32_t multiplier = 1;

    for (int i = 0; i < 4; i++) {
        if (*pos >= len) {
            return false;
        }
        value += (uint32_t)(b[*pos] & 0x7FU) * multiplier;
        if ((b[(*pos)++] & 0x80U) == 0U) {
            *out = value;
            return true;
        }
        multiplier *= 128U;
    }
    return false;
}

static bool u16(const uint8_t *b, size_t len, size_t *pos, uint16_t *out)
{
    if (*pos + 2U > len) {
        return false;
    }
    *out = (uint16_t)((b[*pos] << 8) | b[*pos + 1U]);
    *pos += 2U;
    return true;
}

static bool u32(const uint8_t *b, size_t len, size_t *pos, uint32_t *out)
{
    if (*pos + 4U > len) {
        return false;
    }
    *out = ((uint32_t)b[*pos] << 24) | ((uint32_t)b[*pos + 1U] << 16) | ((uint32_t)b[*pos + 2U] << 8) |
           b[*pos + 3U];
    *pos += 4U;
    return true;
}

static bool properties(const uint8_t *b, size_t end, size_t *pos, fake_connect_t *out)
{
    uint32_t props_len;
    size_t props_end;

    if (!varint(b, end, pos, &props_len) || *pos + props_len > end) {
        return false;
    }
    props_end = *pos + props_len;
    while (*pos < props_end) {
        uint8_t id = b[(*pos)++];
        switch (id) {
        case 0x11:   /* Session Expiry Interval */
            out->has_session_expiry = true;
            if (!u32(b, props_end, pos, &out->session_expiry_s)) {
                return false;
            }
            break;
        case 0x27:   /* Maximum Packet Size */
            if (!u32(b, props_end, pos, &out->max_packet)) {
                return false;
            }
            break;
        case 0x17:   /* Request Problem Information */
            if (*pos >= props_end) {
                return false;
            }
            out->request_problem_info = b[(*pos)++] != 0U;
            break;
        default:
            return false;   /* one the client doesn't send */
        }
    }
    return true;
}

bool fake_broker_read_connect(const iotc_pal_t *p, fake_connect_t *out)
{
    const uint8_t *b = p->tx;
    size_t pos = 1;
    size_t end;
    uint32_t remaining;
    uint16_t name_len;
    uint16_t id_len;
    uint8_t flags;

    memset(out, 0, sizeof(*out));
    out->request_problem_info = true;
    if (p->tx_len < 2U || b[0] != 0x10U || !varint(b, p->tx_len, &pos, &remaining) ||
        pos + remaining > p->tx_len) {
        return false;
    }
    end = pos + remaining;
    out->len = end;
    if (!u16(b, end, &pos, &name_len) || name_len != 4U || pos + 4U > end ||
        memcmp(&b[pos], "MQTT", 4) != 0) {
        return false;
    }
    pos += 4U;
    if (pos + 2U > end) {
        return false;
    }
    out->version = b[pos++];
    flags = b[pos++];
    out->clean_start = (flags & 0x02U) != 0U;
    out->has_will = (flags & 0x04U) != 0U;
    out->will_qos = (uint8_t)((flags >> 3) & 0x03U);
    out->will_retain = (flags & 0x20U) != 0U;
    if ((flags & 0xC1U) != 0U || (!out->has_will && (flags & 0x38U) != 0U)) {
        return false;   /* a user name or a password: never sent; or will flags without a will */
    }
    if (!u16(b, end, &pos, &out->keep_alive_s) || (V5 && !properties(b, end, &pos, out)) ||
        !u16(b, end, &pos, &id_len) || pos + id_len > end || id_len >= sizeof(out->client_id)) {
        return false;
    }
    memcpy(out->client_id, &b[pos], id_len);
    out->client_id[id_len] = '\0';
    pos += id_len;
    if (out->has_will) {
        uint32_t props = 0;
        uint16_t topic_len;

        /* MQTT 5's will properties, which the client sends none of. */
        if ((V5 && (!varint(b, end, &pos, &props) || props != 0U)) || !u16(b, end, &pos, &topic_len) ||
            pos + topic_len > end || topic_len >= sizeof(out->will_topic)) {
            return false;
        }
        memcpy(out->will_topic, &b[pos], topic_len);
        out->will_topic[topic_len] = '\0';
        pos += topic_len;
        if (!u16(b, end, &pos, &out->will_payload_len) || pos + out->will_payload_len > end) {
            return false;
        }
        out->will_payload = &b[pos];
        pos += out->will_payload_len;
    }
    return pos == end;
}

/* --- The broker's other packets ---------------------------------------------- */

/* A packet: the first byte, then the remaining length, then body. */
static void send_packet(iotc_pal_t *p, uint8_t first, const uint8_t *body, size_t len)
{
    uint8_t header[5];
    size_t n = 0;
    size_t rest = len;

    header[n++] = first;
    do {
        uint8_t b = (uint8_t)(rest % 128U);
        rest /= 128U;
        header[n++] = rest != 0U ? (uint8_t)(b | 0x80U) : b;
    } while (rest != 0U);
    fake_pal_server_sends(p, header, n);
    fake_pal_server_sends(p, body, len);
}

/* Properties with an optional Reason String: their length, then them. */
static size_t reason_props(uint8_t *b, const char *reason)
{
    size_t len = reason != NULL ? strlen(reason) : 0U;

    if (reason == NULL) {
        b[0] = 0;
        return 1;
    }
    b[0] = (uint8_t)(3U + len);   /* short strings only */
    b[1] = 0x1F;
    b[2] = (uint8_t)(len >> 8);
    b[3] = (uint8_t)len;
    memcpy(&b[4], reason, len);
    return 4U + len;
}

void fake_broker_connack_receive_max(iotc_pal_t *p, uint16_t receive_max)
{
    if (!V5) {
        fake_broker_connack(p, false, 0, 0);
        return;
    }
    {
    const uint8_t body[] = { 0x00, 0x00, 0x03, 0x21, (uint8_t)(receive_max >> 8), (uint8_t)receive_max };
    send_packet(p, 0x20, body, sizeof(body));
    }
}

void fake_broker_connack_props(iotc_pal_t *p, bool session_present, const uint8_t *props, size_t n)
{
    uint8_t body[3 + 127];

    if (!V5) {
        fake_broker_connack(p, session_present, 0, 0);
        return;
    }
    if (n > 127U) {
        return;   /* the property length in one byte: a test's mistake */
    }
    body[0] = session_present ? 0x01U : 0x00U;   /* acknowledge flags */
    body[1] = 0x00;                              /* success */
    body[2] = (uint8_t)n;
    memcpy(&body[3], props, n);
    send_packet(p, 0x20, body, 3U + n);
}

void fake_broker_puback(iotc_pal_t *p, uint16_t packet_id, uint8_t reason_code, const char *reason)
{
    uint8_t body[128];
    size_t n = 0;

    body[n++] = (uint8_t)(packet_id >> 8);
    body[n++] = (uint8_t)packet_id;
    if (V5 && (reason_code != 0U || reason != NULL)) {   /* else the short form (MQTT 5, 3.4.2.1) */
        body[n++] = reason_code;
        n += reason_props(&body[n], reason);
    }
    send_packet(p, 0x40, body, n);
}

void fake_broker_suback(iotc_pal_t *p, uint16_t packet_id, uint8_t reason_code, const char *reason)
{
    uint8_t body[128];
    size_t n = 0;

    body[n++] = (uint8_t)(packet_id >> 8);
    body[n++] = (uint8_t)packet_id;
    if (V5) {
        n += reason_props(&body[n], reason);
    }
    body[n++] = V5 || reason_code < 0x80U ? reason_code : 0x80U;
    send_packet(p, 0x90, body, n);
}

void fake_broker_unsuback(iotc_pal_t *p, uint16_t packet_id, uint8_t reason_code)
{
    const uint8_t body[] = { (uint8_t)(packet_id >> 8), (uint8_t)packet_id, 0x00, reason_code };
    send_packet(p, 0xB0, body, V5 ? sizeof(body) : 2U);
}

size_t fake_broker_publish_len(const char *topic, size_t len, uint8_t qos)
{
    size_t body = 2U + strlen(topic) + (qos > 0U ? 2U : 0U) + (V5 ? 1U : 0U) + len;
    size_t header = 2U;

    for (size_t rest = body / 128U; rest != 0U; rest /= 128U) {
        header++;
    }
    return header + body;
}

static void publish_flags(iotc_pal_t *p, const char *topic, const void *payload, size_t len, uint8_t qos,
                          uint16_t packet_id, bool retain);

void fake_broker_publish(iotc_pal_t *p, const char *topic, const void *payload, size_t len, uint8_t qos,
                         uint16_t packet_id)
{
    publish_flags(p, topic, payload, len, qos, packet_id, false);
}

void fake_broker_publish_retained(iotc_pal_t *p, const char *topic, const void *payload, size_t len, uint8_t qos,
                                  uint16_t packet_id)
{
    publish_flags(p, topic, payload, len, qos, packet_id, true);
}

static void publish_flags(iotc_pal_t *p, const char *topic, const void *payload, size_t len, uint8_t qos,
                          uint16_t packet_id, bool retain)
{
    static uint8_t body[FAKE_PAL_BUF];
    size_t topic_len = strlen(topic);
    size_t n = 0;

    body[n++] = (uint8_t)(topic_len >> 8);
    body[n++] = (uint8_t)topic_len;
    memcpy(&body[n], topic, topic_len);
    n += topic_len;
    if (qos > 0U) {
        body[n++] = (uint8_t)(packet_id >> 8);
        body[n++] = (uint8_t)packet_id;
    }
    if (V5) {
        body[n++] = 0;   /* no properties */
    }
    if (len > sizeof(body) - n) {
        len = sizeof(body) - n;
    }
    memcpy(&body[n], payload, len);
    send_packet(p, (uint8_t)(0x30U | (uint8_t)(qos << 1) | (retain ? 1U : 0U)), body, n + len);
}

#if !IOTC_MQTT_V311
void fake_broker_publish_props(iotc_pal_t *p, const char *topic, const void *payload, size_t len, uint8_t qos,
                               uint16_t packet_id, const char *content_type, int payload_format, uint32_t expiry_s,
                               bool user_prop)
{
    static uint8_t body[FAKE_PAL_BUF];
    uint8_t props[160];
    size_t topic_len = strlen(topic);
    size_t n = 0;
    size_t k = 0;

    if (payload_format >= 0) {
        props[k++] = 0x01;
        props[k++] = (uint8_t)payload_format;
    }
    if (expiry_s != 0U) {
        props[k++] = 0x02;
        for (int i = 3; i >= 0; i--) {
            props[k++] = (uint8_t)(expiry_s >> (8 * i));
        }
    }
    if (user_prop) {   /* "k": "v" */
        static const uint8_t up[] = { 0x26, 0, 1, 'k', 0, 1, 'v' };
        memcpy(&props[k], up, sizeof(up));
        k += sizeof(up);
    }
    if (content_type != NULL) {
        size_t c = strlen(content_type);
        props[k++] = 0x03;
        props[k++] = (uint8_t)(c >> 8);
        props[k++] = (uint8_t)c;
        for (size_t i = 0; i < c; i++) {   /* a string's bytes, not terminated */
            props[k++] = (uint8_t)content_type[i];
        }
    }
    body[n++] = (uint8_t)(topic_len >> 8);
    body[n++] = (uint8_t)topic_len;
    for (size_t i = 0; i < topic_len; i++) {
        body[n++] = (uint8_t)topic[i];
    }
    if (qos > 0U) {
        body[n++] = (uint8_t)(packet_id >> 8);
        body[n++] = (uint8_t)packet_id;
    }
    body[n++] = (uint8_t)k;   /* under 128: one byte */
    memcpy(&body[n], props, k);
    n += k;
    memcpy(&body[n], payload, len);
    send_packet(p, (uint8_t)(0x30U | (uint8_t)(qos << 1)), body, n + len);
}
#endif

void fake_broker_pingresp(iotc_pal_t *p)
{
    send_packet(p, 0xD0, NULL, 0);
}

#if !IOTC_MQTT_V311
void fake_broker_disconnect(iotc_pal_t *p, uint8_t reason_code)
{
    const uint8_t body[] = { reason_code, 0x00 };
    send_packet(p, 0xE0, body, sizeof(body));
}
#endif

/* --- What the client sent ------------------------------------------------------ */

bool fake_broker_next(const iotc_pal_t *p, size_t *pos, fake_packet_t *out)
{
    size_t at = *pos + 1U;
    uint32_t remaining;

    if (*pos + 2U > p->tx_len || !varint(p->tx, p->tx_len, &at, &remaining) || at + remaining > p->tx_len) {
        return false;
    }
    out->type = (uint8_t)(p->tx[*pos] & 0xF0U);
    out->flags = (uint8_t)(p->tx[*pos] & 0x0FU);
    out->body = &p->tx[at];
    out->len = remaining;
    *pos = at + remaining;
    return true;
}

/* Skip a property list. */
static bool skip_props(const uint8_t *b, size_t end, size_t *pos)
{
    uint32_t len;

    if (!V5) {
        return true;
    }
    if (!varint(b, end, pos, &len) || *pos + len > end) {
        return false;
    }
    *pos += len;
    return true;
}

/* A PUBLISH's properties (MQTT 5, 3.3.2.3), the three the client knows
 * read, the rest counted. */
static bool publish_props(const uint8_t *b, size_t end, size_t *pos, fake_publish_t *out)
{
    uint32_t len;
    size_t stop;

    out->payload_format = -1;
    out->expiry_s = -1;
    if (!V5) {
        return true;
    }
    if (!varint(b, end, pos, &len) || *pos + len > end) {
        return false;
    }
    stop = *pos + len;
    while (*pos < stop) {
        uint8_t id = b[(*pos)++];
        uint16_t n = 0;
        uint32_t v = 0;

        switch (id) {
        case 0x01:   /* Payload Format Indicator */
            if (*pos >= stop) {
                return false;
            }
            out->payload_format = b[(*pos)++];
            break;
        case 0x02:   /* Message Expiry Interval */
            if (!u32(b, stop, pos, &v)) {
                return false;
            }
            out->expiry_s = v;
            break;
        case 0x03:   /* Content Type */
            if (!u16(b, stop, pos, &n) || *pos + n > stop || n >= sizeof(out->content_type)) {
                return false;
            }
            memcpy(out->content_type, &b[*pos], n);
            out->content_type[n] = '\0';
            out->has_content_type = true;
            *pos += n;
            break;
        default:
            return false;   /* the client sends no other */
        }
    }
    return true;
}

bool fake_broker_parse_publish(const fake_packet_t *k, fake_publish_t *out)
{
    size_t pos = 0;
    uint16_t topic_len;

    memset(out, 0, sizeof(*out));
    if (k->type != 0x30U) {
        return false;
    }
    out->qos = (uint8_t)((k->flags >> 1) & 3U);
    out->retain = (k->flags & 1U) != 0U;
    out->dup = (k->flags & 8U) != 0U;
    if (!u16(k->body, k->len, &pos, &topic_len) || pos + topic_len > k->len || topic_len >= sizeof(out->topic)) {
        return false;
    }
    memcpy(out->topic, &k->body[pos], topic_len);
    pos += topic_len;
    if (out->qos > 0U && !u16(k->body, k->len, &pos, &out->packet_id)) {
        return false;
    }
    if (!publish_props(k->body, k->len, &pos, out)) {
        return false;
    }
    out->payload = &k->body[pos];
    out->payload_len = k->len - pos;
    return true;
}

bool fake_broker_parse_sub(const fake_packet_t *k, uint16_t *packet_id, char *filter, size_t cap,
                           uint8_t *options)
{
    size_t pos = 0;
    uint16_t len;

    if ((k->type != 0x80U && k->type != 0xA0U) || k->flags != 2U) {
        return false;
    }
    if (!u16(k->body, k->len, &pos, packet_id) || !skip_props(k->body, k->len, &pos) ||
        !u16(k->body, k->len, &pos, &len) || pos + len > k->len || len >= cap) {
        return false;
    }
    memcpy(filter, &k->body[pos], len);
    filter[len] = '\0';
    pos += len;
    *options = 0;
    if (k->type == 0x80U) {
        if (pos + 1U != k->len) {
            return false;
        }
        *options = k->body[pos];
    } else if (pos != k->len) {
        return false;
    }
    return true;
}

bool fake_broker_parse_puback(const fake_packet_t *k, uint16_t *packet_id)
{
    size_t pos = 0;
    return k->type == 0x40U && u16(k->body, k->len, &pos, packet_id);
}
