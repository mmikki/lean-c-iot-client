#include "fake_broker.h"

#include <string.h>

size_t fake_broker_connack_bytes(uint8_t *buf, size_t cap, bool session_present, uint8_t reason_code,
                                 uint32_t max_packet)
{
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
    if ((flags & 0xFDU) != 0U) {
        return false;   /* a will, a user name or a password: not sent yet */
    }
    if (!u16(b, end, &pos, &out->keep_alive_s) || !properties(b, end, &pos, out) ||
        !u16(b, end, &pos, &id_len) || pos + id_len != end || id_len >= sizeof(out->client_id)) {
        return false;
    }
    memcpy(out->client_id, &b[pos], id_len);
    out->client_id[id_len] = '\0';
    return true;
}
