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
    if (len == 0U) {
        return;
    }
    if (len > sizeof(p->rx) - p->rx_len) {
        len = sizeof(p->rx) - p->rx_len;
    }
    memcpy(p->rx + p->rx_len, data, len);
    p->rx_len += len;
}

int fake_pal_find_log_from(const iotc_pal_t *p, const char *event, int from)
{
    for (unsigned int i = from < 0 ? 0U : (unsigned int)from; i < p->n_log; i++) {
        if (strcmp(p->log[i].e.event, event) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int fake_pal_find_log(const iotc_pal_t *p, const char *event)
{
    return fake_pal_find_log_from(p, event, 0);
}

const iotc_log_field_t *fake_pal_log_field(const iotc_pal_t *p, int i, const char *key)
{
    if (i < 0 || (unsigned int)i >= p->n_log) {
        return NULL;
    }
    for (uint8_t f = 0; f < p->log[i].e.n_fields; f++) {
        if (strcmp(p->log[i].fields[f].key, key) == 0) {
            return &p->log[i].fields[f];
        }
    }
    return NULL;
}

const char *fake_pal_log_str(const iotc_pal_t *p, int i, const char *key)
{
    const iotc_log_field_t *f = fake_pal_log_field(p, i, key);
    return f != NULL && f->type == IOTC_FIELD_STR ? f->v.str.s : "";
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
    if (p->send_blocked) {
        return IOTC_PAL_WOULD_BLOCK;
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
    if (p->recv_room != 0U && len > p->recv_room) {
        len = p->recv_room;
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
        fake_pal_log_t *l = &p->log[p->n_log++];
        uint8_t n = e->n_fields < FAKE_PAL_LOG_FIELDS ? e->n_fields : FAKE_PAL_LOG_FIELDS;

        l->e = *e;
        l->e.n_fields = n;
        l->e.fields = l->fields;
        for (uint8_t f = 0; f < n; f++) {
            l->fields[f] = e->fields[f];
            if (e->fields[f].type == IOTC_FIELD_STR) {
                size_t len = e->fields[f].v.str.len;
                if (len > FAKE_PAL_LOG_STR - 1U) {
                    len = FAKE_PAL_LOG_STR - 1U;
                }
                memcpy(l->strs[f], e->fields[f].v.str.s, len);
                l->strs[f][len] = '\0';
                l->fields[f].v.str.s = l->strs[f];
                l->fields[f].v.str.len = len;
            }
        }
    }
}

iotc_status_t pal_device_info(iotc_pal_t *p, iotc_json_writer_t *w)
{
    if (p->model != NULL) {
        iotc_json_str(w, "model", p->model);
    }
    return IOTC_OK;
}
