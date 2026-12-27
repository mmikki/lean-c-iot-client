#include "fake_pal.h"

#include <dlfcn.h>
#include <p11-kit/pkcs11.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotc_log_names.h"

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
    uint16_t id = iotc_log_event_id(event);

    for (unsigned int i = from < 0 ? 0U : (unsigned int)from; i < p->n_log && id != 0U; i++) {
        if (p->log[i].e.id == id) {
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
    uint8_t k = iotc_log_key_id(key);

    if (i < 0 || (unsigned int)i >= p->n_log || k == 0U) {
        return NULL;
    }
    for (uint8_t f = 0; f < p->log[i].e.n_fields; f++) {
        if (p->log[i].fields[f].key == k) {
            return &p->log[i].fields[f];
        }
    }
    return NULL;
}

const char *fake_pal_log_str(const iotc_pal_t *p, int i, const char *key)
{
    const iotc_log_field_t *f = fake_pal_log_field(p, i, key);
    const char *name;

    if (f == NULL) {
        return "";
    }
    if (f->type == IOTC_FIELD_STR) {
        return f->v.str.s;
    }
    name = f->type == IOTC_FIELD_NAME ? iotc_log_value_name(f->key, f->v.u32) : NULL;
    return name != NULL ? name : "";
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
    return p->send_closed ? IOTC_PAL_CLOSED : (int)len;
}

int pal_sock_recv(iotc_pal_t *p, uint8_t *buf, size_t len)
{
    size_t left = p->rx_len - p->rx_pos;
    if (p->on_recv != NULL) {
        p->on_recv();
        return IOTC_PAL_ERROR;
    }
    if (left == 0U) {
        return p->rx_closed ? IOTC_PAL_CLOSED : IOTC_PAL_WOULD_BLOCK;
    }
    if (len > left) {
        len = left;
    }
    if (p->recv_room != 0U && len > p->recv_room) {
        len = p->recv_room;
    }
    p->now_ms += p->recv_cost_ms;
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

/* As the Linux PAL will: the library at module_path, loaded once. Tests
 * use SoftHSM2's. */
iotc_status_t pal_pkcs11(iotc_pal_t *p, const char *module_path, void **functions)
{
    static void *lib;
    static char loaded[256];
    CK_C_GetFunctionList get_list;
    CK_FUNCTION_LIST_PTR list = NULL;

    *functions = NULL;
    if (module_path == NULL || strlen(module_path) >= sizeof(loaded)) {
        return IOTC_E_NOT_FOUND;
    }
    if (lib == NULL || strcmp(loaded, module_path) != 0) {
        if (lib != NULL) {
            (void)dlclose(lib);
        }
        lib = dlopen(module_path, RTLD_NOW | RTLD_LOCAL);
        if (lib == NULL) {
            loaded[0] = '\0';
            return IOTC_E_NOT_FOUND;
        }
        memcpy(loaded, module_path, strlen(module_path) + 1U);   /* fits: checked above */
        p->pkcs11_loads++;
    }
    /* dlsym() gives an object pointer; POSIX allows the cast. Called
     * through PKCS#11's own type, as the Linux PAL calls it. */
    *(void **)(&get_list) = dlsym(lib, "C_GetFunctionList");
    if (get_list == NULL || get_list(&list) != CKR_OK) {
        return IOTC_E_NOT_FOUND;
    }
    *functions = list;
    if (p->pkcs11_wrap != NULL) {
        *functions = p->pkcs11_wrap(*functions);
    }
    return IOTC_OK;
}

iotc_status_t pal_random(iotc_pal_t *p, uint8_t *buf, size_t len)
{
    if (p->on_random != NULL) {
        p->on_random();
    }
    if (p->random_fails) {
        return IOTC_E_INTERNAL;
    }
    for (size_t i = 0; i < len; i++) {
        buf[i] = p->random_pos < p->random_len ? p->random[p->random_pos++] : p->next_random++;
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
    if (p->device_info != NULL) {
        return p->device_info(w);
    }
    if (p->model != NULL) {
        iotc_json_str(w, "model", p->model);
    }
    return IOTC_OK;
}

iotc_status_t pal_health(iotc_pal_t *p, iotc_json_writer_t *w)
{
    return p->health != NULL ? p->health(w) : IOTC_OK;
}

iotc_status_t pal_segments(iotc_pal_t *p, uint32_t *sent, uint32_t *resent)
{
    *sent = p->segments_sent;
    *resent = p->segments_resent;
    return p->segments_known ? IOTC_OK : IOTC_E_NOT_FOUND;
}

/* --- Storage (CFG-6) ------------------------------------------------------------- */

static int record_index(const iotc_pal_t *p, const char *name)
{
    for (int i = 0; i < FAKE_PAL_RECORDS; i++) {
        if (p->store.records[i].name[0] != '\0' && strcmp(p->store.records[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

const uint8_t *fake_pal_record(const iotc_pal_t *p, const char *name, size_t *len)
{
    int i = record_index(p, name);

    if (i < 0) {
        return NULL;
    }
    *len = p->store.records[i].len;
    return p->store.records[i].data;
}

void fake_pal_put_record(iotc_pal_t *p, const char *name, const void *data, size_t len)
{
    int i = record_index(p, name);

    for (int k = 0; i < 0 && k < FAKE_PAL_RECORDS; k++) {
        if (p->store.records[k].name[0] == '\0') {
            i = k;
        }
    }
    if (i < 0 || len > FAKE_PAL_RECORD || strlen(name) >= sizeof(p->store.records[0].name)) {
        abort();   /* the test's mistake */
    }
    (void)snprintf(p->store.records[i].name, sizeof(p->store.records[i].name), "%s", name);
    memcpy(p->store.records[i].data, data, len);
    p->store.records[i].len = len;
}

iotc_status_t pal_store_read(iotc_pal_t *p, const char *name, uint8_t *buf, size_t cap, size_t *len)
{
    int i = record_index(p, name);

    *len = 0;
    if (p->store.none || i < 0) {
        return IOTC_E_NOT_FOUND;
    }
    if (p->store.records[i].len > cap) {
        return IOTC_E_TOO_LARGE;
    }
    memcpy(buf, p->store.records[i].data, p->store.records[i].len);
    *len = p->store.records[i].len;
    return IOTC_OK;
}

iotc_status_t pal_store_read_at(iotc_pal_t *p, const char *name, size_t offset, uint8_t *buf, size_t len,
                                size_t *got)
{
    int i = record_index(p, name);
    size_t have;

    *got = 0;
    if (p->store.none || i < 0) {
        return IOTC_E_NOT_FOUND;
    }
    have = p->store.records[i].len;
    if (offset < have) {
        *got = have - offset < len ? have - offset : len;
        memcpy(buf, &p->store.records[i].data[offset], *got);
    }
    return IOTC_OK;
}

iotc_status_t pal_store_write(iotc_pal_t *p, const char *name, const iotc_blob_t *parts, size_t n)
{
    uint8_t data[FAKE_PAL_RECORD] = { 0 };
    size_t len = 0;

    if (p->store.none) {
        return IOTC_E_NOT_FOUND;
    }
    p->store.writes++;
    if (p->store.write_fails != IOTC_OK) {
        return p->store.write_fails;
    }
    if (p->store.writes == p->store.fail_at) {
        return IOTC_E_INTERNAL;
    }
    for (size_t k = 0; k < n; k++) {
        if (parts[k].len > sizeof(data) - len) {
            return IOTC_E_TOO_LARGE;
        }
        memcpy(&data[len], parts[k].data, parts[k].len);
        len += parts[k].len;
    }
    fake_pal_put_record(p, name, data, len);
    return IOTC_OK;
}

void pal_store_erase(iotc_pal_t *p, const char *name)
{
    int i = record_index(p, name);

    p->store.erases++;
    if (i >= 0) {
        memset(&p->store.records[i], 0, sizeof(p->store.records[i]));
    }
}
