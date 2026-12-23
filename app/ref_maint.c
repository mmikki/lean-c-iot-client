/*
 * The reference applications' maintenance orders: ref_maint.h. The record
 * is RECORD_V1, the mark (1: not started since), then the ID's characters.
 */
#include "ref_maint.h"

#include <string.h>

#include "iotc/iotc_json.h"

#define RECORD_V1 1U
#define HEADER 2U

static iotc_status_t keep(iotc_pal_t *pal, const char *id, bool mark)
{
    const uint8_t header[HEADER] = { RECORD_V1, mark ? 1U : 0U };
    const iotc_blob_t parts[] = { { header, sizeof(header) }, { (const uint8_t *)id, strlen(id) } };

    return pal_store_write(pal, REF_MAINT_RECORD, parts, 2);
}

bool ref_maint_start(ref_maint_t *m, iotc_pal_t *pal)
{
    uint8_t record[HEADER + REF_NAME_MAX];
    size_t len = 0;

    memset(m, 0, sizeof(*m));
    if (pal_store_read(pal, REF_MAINT_RECORD, record, sizeof(record), &len) != IOTC_OK || len <= HEADER ||
        record[0] != RECORD_V1 || !ref_name_ok((const char *)&record[HEADER], len - HEADER)) {
        return false;   /* none, or damaged: as none, for the device must start */
    }
    memcpy(m->last, &record[HEADER], len - HEADER);   /* the rest is 0 */
    if (record[1] == 0U) {
        return false;
    }
    (void)keep(pal, m->last, false);   /* if it fails, the next start says so once more */
    return true;
}

ref_order_t ref_maint_order(ref_maint_t *m, const uint8_t *order, size_t len, bool retained)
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
    if (m->asked || (update && m->update) || (strlen(m->last) == id_len && memcmp(m->last, id, id_len) == 0)) {
        return REF_ORDER_DONE;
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

iotc_status_t ref_maint_done(const ref_maint_t *m, iotc_pal_t *pal, bool mark)
{
    return keep(pal, m->next, mark);
}

iotc_status_t ref_maint_taken(ref_maint_t *m, iotc_pal_t *pal)
{
    m->update = false;
    memcpy(m->last, m->update_id, sizeof(m->last));
    return keep(pal, m->last, false);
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
    case REF_ORDER_RETAINED:
        return "retained";
    case REF_ORDER_UNKNOWN:
        return "unknown";
    case REF_ORDER_MALFORMED:
        break;
    }
    return "malformed";
}
