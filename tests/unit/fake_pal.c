#include "fake_pal.h"

#include <string.h>

void fake_pal_init(iotc_pal_t *p)
{
    memset(p, 0, sizeof(*p));
    p->resolve_result = IOTC_PAL_PENDING;
    p->connect_result = IOTC_PAL_PENDING;
}

void fake_pal_server_sends(iotc_pal_t *p, const void *data, size_t len)
{
    if (len > sizeof(p->rx) - p->rx_len) {
        len = sizeof(p->rx) - p->rx_len;
    }
    memcpy(p->rx + p->rx_len, data, len);
    p->rx_len += len;
}

int fake_pal_find_log(const iotc_pal_t *p, const char *event)
{
    for (unsigned int i = 0; i < p->n_log; i++) {
        if (strcmp(p->log[i].event, event) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int pal_resolve_start(iotc_pal_t *p, const char *host)
{
    size_t n = strlen(host);
    if (n >= sizeof(p->resolving)) {
        return IOTC_PAL_ERROR;
    }
    memcpy(p->resolving, host, n + 1);
    return 0;
}

int pal_resolve_poll(iotc_pal_t *p, iotc_addr_t *out)
{
    if (p->resolve_result == 0) {
        *out = p->resolved;
    }
    return p->resolve_result;
}

int pal_sock_connect(iotc_pal_t *p, const iotc_addr_t *a, uint16_t port)
{
    (void)a;
    p->connecting = true;
    p->closed = false;
    p->port = port;
    return 0;
}

int pal_sock_connect_poll(iotc_pal_t *p)
{
    if (!p->connecting) {
        return IOTC_PAL_ERROR;
    }
    return p->connect_result;
}

int pal_sock_send(iotc_pal_t *p, const uint8_t *buf, size_t len)
{
    if (p->closed) {
        return IOTC_PAL_ERROR;
    }
    if (p->send_room != 0U && len > p->send_room) {
        len = p->send_room;
    }
    if (len > sizeof(p->tx) - p->tx_len) {
        len = sizeof(p->tx) - p->tx_len;
    }
    if (len == 0U) {
        return IOTC_PAL_WOULD_BLOCK;
    }
    memcpy(p->tx + p->tx_len, buf, len);
    p->tx_len += len;
    return (int)len;
}

int pal_sock_recv(iotc_pal_t *p, uint8_t *buf, size_t len)
{
    size_t left = p->rx_len - p->rx_pos;
    if (left == 0U) {
        return p->rx_closed ? IOTC_PAL_CLOSED : IOTC_PAL_WOULD_BLOCK;
    }
    if (len > left) {
        len = left;
    }
    memcpy(buf, p->rx + p->rx_pos, len);
    p->rx_pos += len;
    return (int)len;
}

void pal_sock_close(iotc_pal_t *p)
{
    p->connecting = false;
    p->closed = true;
}

uint32_t pal_now_ms(iotc_pal_t *p)
{
    return p->now_ms;
}

void pal_wait(iotc_pal_t *p, uint32_t deadline_ms, unsigned int want)
{
    p->waited_until = deadline_ms;
    p->waited_want = want;
}

void pal_wake(iotc_pal_t *p)
{
    p->wakes++;
}

void pal_lock(iotc_pal_t *p)
{
    p->locks++;
}

void pal_unlock(iotc_pal_t *p)
{
    p->locks--;
}

iotc_status_t pal_random(iotc_pal_t *p, uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        buf[i] = p->next_random++;
    }
    return IOTC_OK;
}

iotc_status_t pal_wall_time(iotc_pal_t *p, int64_t *unix_s)
{
    if (!p->wall_time_known) {
        return IOTC_E_NOT_FOUND;
    }
    *unix_s = p->wall_time;
    return IOTC_OK;
}

void pal_log(iotc_pal_t *p, const iotc_log_event_t *e)
{
    if (p->n_log < FAKE_PAL_LOG) {
        p->log[p->n_log] = *e;   /* the fields aren't kept: they live in the caller's frame */
        p->log[p->n_log].fields = NULL;
        p->n_log++;
    }
}

iotc_status_t pal_device_info(iotc_pal_t *p, iotc_json_writer_t *w)
{
    /* The JSON writer comes in step 2 (api-design.md, section 10); this
     * fake then writes a model the test sets. */
    (void)p;
    (void)w;
    return IOTC_OK;
}
