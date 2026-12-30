/*
 * The reference applications' maintenance orders: ref_maint.h. The last order's
 * record is RECORD_V1, the mark (1: not started since), then the ID's
 * characters. The other's is ORDERS_V1, what is used of the restarts and of the
 * updates, then the last IDs, the newest first, each with a space before it.
 */
#include "ref_maint.h"

#include <string.h>

#include "iotc/iotc_json.h"

#define RECORD_V1 1U
#define HEADER 2U
#define ORDERS_V1 1U
#define ORDERS_HEADER 3U
#define ORDERS_SIZE (ORDERS_HEADER + REF_ORDERS_MAX * (REF_NAME_MAX + 1U))

static iotc_status_t keep(iotc_pal_t *pal, const char *id, bool mark)
{
    const uint8_t header[HEADER] = { RECORD_V1, mark ? 1U : 0U };
    const iotc_blob_t parts[] = { { header, sizeof(header) }, { (const uint8_t *)id, strlen(id) } };

    return pal_store_write(pal, REF_MAINT_RECORD, parts, 2);
}

static bool same(const char *a, const char *id, size_t len)
{
    return strlen(a) == len && memcmp(a, id, len) == 0;
}

/* Is it one of the last ones done? */
static bool known(const ref_maint_t *m, const char *id, size_t len)
{
    bool found = false;

    for (size_t i = 0; i < REF_ORDERS_MAX; i++) {
        found = found || same(m->before[i], id, len);
    }
    return found;
}

/* The newest: the others move back, and the oldest goes. */
static void put_first(ref_maint_t *m, const char *id)
{
    memmove(m->before[1], m->before[0], sizeof(m->before) - sizeof(m->before[0]));
    memcpy(m->before[0], id, sizeof(m->before[0]));
}

/* --- The orders' record ------------------------------------------------------- */

static iotc_status_t keep_orders(const ref_maint_t *m, iotc_pal_t *pal)
{
    const uint8_t header[ORDERS_HEADER] = { ORDERS_V1, (uint8_t)m->restarts.used, (uint8_t)m->updated.used };
    iotc_blob_t parts[1U + 2U * REF_ORDERS_MAX] = { { header, sizeof(header) } };
    size_t n = 1;

    for (size_t i = 0; i < REF_ORDERS_MAX; i++) {
        if (m->before[i][0] == '\0') {
            continue;
        }
        parts[n].data = (const uint8_t *)" ";
        parts[n++].len = 1;
        parts[n].data = (const uint8_t *)m->before[i];
        parts[n++].len = strlen(m->before[i]);
    }
    return pal_store_write(pal, REF_ORDERS_RECORD, parts, n);
}

/* The IDs after the header: false if they aren't as written. */
static bool read_ids(ref_maint_t *m, const uint8_t *at, size_t len)
{
    for (size_t i = 0; i < REF_ORDERS_MAX && len != 0U; i++) {
        size_t n = 0;

        if (*at != (uint8_t)' ') {
            return false;
        }
        at++;
        len--;
        while (n < len && at[n] != (uint8_t)' ') {
            n++;
        }
        if (!ref_name_ok((const char *)at, n)) {
            return false;
        }
        memcpy(m->before[i], at, n);   /* the rest is 0 */
        at += n;
        len -= n;
    }
    return len == 0U;
}

static void read_orders(ref_maint_t *m, iotc_pal_t *pal)
{
    uint8_t record[ORDERS_SIZE];
    size_t len = 0;
    const iotc_status_t s = pal_store_read(pal, REF_ORDERS_RECORD, record, sizeof(record), &len);

    if (s == IOTC_E_NOT_FOUND) {
        return;   /* no order yet, or none since an older version ran */
    }
    if (s == IOTC_OK && len >= ORDERS_HEADER && record[0] == ORDERS_V1 && record[1] <= REF_MAINT_BURST &&
        record[2] <= REF_MAINT_BURST && read_ids(m, &record[ORDERS_HEADER], len - ORDERS_HEADER)) {
        m->restarts.used = record[1];
        m->updated.used = record[2];
        return;
    }
    memset(m->before, 0, sizeof(m->before));   /* damaged: closed, until time opens it */
    m->restarts.used = REF_MAINT_BURST;
    m->updated.used = REF_MAINT_BURST;
}

/* The two records tell the same after this: the last order done is the newest. */
static void agree(ref_maint_t *m)
{
    if (strcmp(m->before[0], m->last) == 0) {
        return;
    }
    if (strcmp(m->before[1], m->last) == 0) {   /* the power failed between the two: counted, but not done */
        memmove(m->before[0], m->before[1], sizeof(m->before) - sizeof(m->before[0]));
    } else if (m->last[0] != '\0') {
        put_first(m, m->last);   /* an older version did it, and kept only the last */
    }
}

/* The order is done: remember it, counted by its caller, before it is done. */
static iotc_status_t remember(ref_maint_t *m, iotc_pal_t *pal, const char *id, bool mark)
{
    iotc_status_t s;

    put_first(m, id);
    s = keep_orders(m, pal);   /* first: if the power fails between the two, agree() sees it */
    return s == IOTC_OK ? keep(pal, id, mark) : s;
}

/* --- Orders ------------------------------------------------------------------------ */

bool ref_maint_start(ref_maint_t *m, iotc_pal_t *pal)
{
    uint8_t record[HEADER + REF_NAME_MAX];
    size_t len = 0;
    bool good;

    memset(m, 0, sizeof(*m));
    m->restart_rule = (ref_limit_rule_t){ REF_MAINT_BURST, REF_RESTART_EVERY_S };
    m->update_rule = (ref_limit_rule_t){ REF_MAINT_BURST, REF_UPDATE_EVERY_S };
    read_orders(m, pal);
    good = pal_store_read(pal, REF_MAINT_RECORD, record, sizeof(record), &len) == IOTC_OK && len > HEADER &&
           record[0] == RECORD_V1 && ref_name_ok((const char *)&record[HEADER], len - HEADER);
    if (good) {   /* if not: none, or damaged, which is as none, for the device must start */
        memcpy(m->last, &record[HEADER], len - HEADER);   /* the rest is 0 */
    }
    agree(m);
    if (!good || record[1] == 0U) {
        return false;
    }
    (void)keep(pal, m->last, false);   /* if it fails, the next start says so once more */
    return true;
}

void ref_maint_every(ref_maint_t *m, uint32_t every_s)
{
    m->restart_rule.every_s = every_s;
    m->update_rule.every_s = every_s;
}

ref_order_t ref_maint_order(ref_maint_t *m, const uint8_t *order, size_t len, bool retained, uint32_t now_s)
{
    iotc_json_t j;
    const char *op, *id, *version = NULL;
    size_t op_len, id_len, version_len = 0;
    bool update;

    if (retained) {
        return REF_ORDER_RETAINED;
    }
    if (iotc_json_parse(&j, (const char *)order, len) != IOTC_OK ||
        iotc_json_get_str(&j, "op", &op, &op_len) != IOTC_OK || !ref_name_ok(op, op_len)) {
        return REF_ORDER_MALFORMED;
    }
    update = m->updates && op_len == strlen("update") && memcmp(op, "update", op_len) == 0;
    if (!update && (op_len != strlen("restart") || memcmp(op, "restart", op_len) != 0)) {
        return REF_ORDER_UNKNOWN;
    }
    if (iotc_json_get_str(&j, "id", &id, &id_len) != IOTC_OK || !ref_name_ok(id, id_len) ||
        (update && (iotc_json_get_str(&j, "version", &version, &version_len) != IOTC_OK ||
                    !ref_name_ok(version, version_len)))) {
        return REF_ORDER_MALFORMED;
    }
    if (m->asked || (update && m->update) || known(m, id, id_len)) {
        return REF_ORDER_DONE;
    }
    if (!(update ? ref_limit_left(&m->updated, &m->update_rule, now_s)
                 : ref_limit_left(&m->restarts, &m->restart_rule, now_s))) {
        return REF_ORDER_TOO_OFTEN;   /* counted when it is done, as one that isn't costs nothing */
    }
    if (update) {
        memcpy(m->update_id, id, id_len);
        m->update_id[id_len] = '\0';
        memcpy(m->version, version, version_len);
        m->version[version_len] = '\0';
        m->update = true;
        return REF_ORDER_UPDATE;
    }
    memcpy(m->next, id, id_len);
    m->next[id_len] = '\0';
    m->asked = true;
    return REF_ORDER_RESTART;
}

bool ref_maint_done(ref_maint_t *m, iotc_pal_t *pal, bool mark, uint32_t now_s, bool *kept)
{
    const uint32_t unstored_s = m->restart_rule.every_s < REF_UNSTORED_S ? m->restart_rule.every_s : REF_UNSTORED_S;

    if (m->counted) {
        if (!same(m->before[0], m->next, strlen(m->next))) {   /* another order was done since */
            put_first(m, m->next);
            (void)keep_orders(m, pal);
        }
        *kept = keep(pal, m->next, mark) == IOTC_OK;
        return true;
    }
    (void)ref_limit_take(&m->restarts, &m->restart_rule, now_s);
    *kept = remember(m, pal, m->next, mark) == IOTC_OK;
    if (*kept || now_s >= unstored_s) {
        return true;
    }
    m->asked = false;
    memset(m->before[0], 0, sizeof(m->before[0]));   /* not done, so not known */
    return false;
}

void ref_maint_restart(ref_maint_t *m, const char *id)
{
    size_t len = strlen(id);

    len = len < REF_NAME_MAX ? len : REF_NAME_MAX;
    memset(m->next, 0, sizeof(m->next));
    memcpy(m->next, id, len);
    m->counted = true;
    m->asked = true;
}

iotc_status_t ref_maint_taken(ref_maint_t *m, iotc_pal_t *pal, uint32_t now_s)
{
    m->update = false;
    (void)ref_limit_take(&m->updated, &m->update_rule, now_s);
    memcpy(m->last, m->update_id, sizeof(m->last));
    return remember(m, pal, m->last, false);
}

const char *ref_order_name(ref_order_t o)
{
    switch (o) {
    case REF_ORDER_RESTART:
        return "restart";
    case REF_ORDER_UPDATE:
        return "update";
    case REF_ORDER_DONE:
        return "done";
    case REF_ORDER_TOO_OFTEN:
        return "too_often";
    case REF_ORDER_RETAINED:
        return "retained";
    case REF_ORDER_UNKNOWN:
        return "unknown";
    case REF_ORDER_MALFORMED:
        break;
    }
    return "malformed";
}
