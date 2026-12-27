/*
 * TCP segments counted from the packets that go out (segments.h). A segment
 * is sent again if its last byte isn't past the last one sent before: its
 * sequence number says so.
 *
 * Written by the IP task and read by the client's: each number is one
 * aligned word, and a report that has one of the two a segment older than
 * the other says nothing wrong. The peer changes while no connection of the
 * client's is open; what an older one still sends then isn't counted.
 */
#include "segments.h"

#define ETHERNET_HEADER 14U
#define IP_HEADER_MIN 20U
#define TCP_HEADER_MIN 20U
#define PROTOCOL_TCP 6U
#define FLAG_FIN 0x01U
#define FLAG_SYN 0x02U

static struct {
    volatile uint32_t to_ip;        /* as read16() and read32() read them */
    volatile uint32_t to_port;      /* 0: nobody */
    volatile uint32_t seen;
    volatile uint32_t sent;
    volatile uint32_t resent;
    volatile uint32_t from_port;    /* the connection now; 0: none yet */
    uint32_t next;                  /* the sequence number after the last byte sent */
} seg;

static uint32_t read16(const uint8_t *b)
{
    return ((uint32_t)b[0] << 8) | b[1];
}

static uint32_t read32(const uint8_t *b)
{
    return (read16(b) << 16) | read16(&b[2]);
}

void iotc_pal_freertos_segments_to(const uint8_t ip[4], uint16_t port)
{
    seg.to_port = 0;
    seg.from_port = 0;      /* the next SYN begins, also from a port used before */
    seg.to_ip = read32(ip);
    seg.to_port = read16((const uint8_t *)&port);
}

bool iotc_pal_freertos_segments(uint32_t *sent, uint32_t *resent)
{
    *sent = seg.sent;
    *resent = seg.resent;
    return seg.seen != 0U;
}

void iotc_pal_freertos_sent(const uint8_t *frame, size_t len)
{
    const uint8_t *ip = &frame[ETHERNET_HEADER];
    const uint8_t *tcp;
    uint32_t ip_header;
    uint32_t headers;
    uint32_t total;
    uint32_t data;
    uint32_t end;
    uint8_t flags;

    seg.seen = 1;
    if (len < ETHERNET_HEADER + IP_HEADER_MIN + TCP_HEADER_MIN || read16(&frame[12]) != 0x0800U ||
        (ip[0] >> 4) != 4U || ip[9] != PROTOCOL_TCP || seg.to_port == 0U || read32(&ip[16]) != seg.to_ip) {
        return;
    }
    ip_header = 4U * (ip[0] & 0x0FU);
    total = read16(&ip[2]);         /* not the frame's length: a short one is filled up */
    if (ip_header < IP_HEADER_MIN || total < ip_header + TCP_HEADER_MIN || len < ETHERNET_HEADER + total) {
        return;
    }
    tcp = &ip[ip_header];
    headers = ip_header + 4U * ((uint32_t)tcp[12] >> 4);
    if (read16(&tcp[2]) != seg.to_port || total < headers) {
        return;
    }
    flags = tcp[13];
    data = total - headers;
    end = read32(&tcp[4]) + data + ((flags & (FLAG_SYN | FLAG_FIN)) != 0U ? 1U : 0U);
    if ((flags & FLAG_SYN) != 0U && seg.from_port != read16(tcp)) {
        seg.from_port = read16(tcp);    /* a new connection */
        seg.next = end;
        return;
    }
    if (seg.from_port != read16(tcp) || end == read32(&tcp[4])) {
        return;                         /* an older connection's, or no more than an acknowledgement */
    }
    seg.sent += data != 0U ? 1U : 0U;
    if ((int32_t)(end - seg.next) > 0) {
        seg.next = end;
    } else {
        seg.resent++;
    }
}
