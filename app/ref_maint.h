/*
 * The reference applications' maintenance (app/iotc_ref.c and
 * app/freertos/iotc_ref_fw.c): an order on c2d/{serial}/maint to restart
 * the device, done once (docs/api-design.md, section 35;
 * docs/maintenance-guide.md).
 *
 * {"op":"restart","id":"r-17"}: the ID is needed, 1 to REF_NAME_MAX
 * characters of [A-Za-z0-9._:-]. The same ID as the last one done isn't
 * done again, and a retained order never. There is no reply, as a held
 * device can send none: the next registration has the last order done.
 *
 * The client's task only. The message handler calls ref_maint_order(),
 * which only notes the order, so the message is acknowledged; the main
 * loop then stops the application's work, calls ref_maint_done(), and
 * restarts, also if that fails.
 *
 * {"op":"update","id":"u-42","version":"1.3.0"} (section 38) is for an
 * application that has said it can update, by ref_maint_t.updates. The version
 * has the ID's characters: who installs it checks it further. The main loop hands
 * it on, and calls ref_maint_taken().
 */
#ifndef REF_MAINT_H
#define REF_MAINT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "iotc_pal.h"
#include "ref_commands.h"

#define REF_MAINT_RECORD "ref_maint"   /* its record in the PAL's storage */

typedef enum {
    REF_ORDER_RESTART,      /* to do: ref_maint_t.asked */
    REF_ORDER_UPDATE,       /* to do: ref_maint_t.update */
    REF_ORDER_DONE,         /* the last one done, again; or one is under way */
    REF_ORDER_RETAINED,
    REF_ORDER_UNKNOWN,      /* another "op" */
    REF_ORDER_MALFORMED
} ref_order_t;

typedef struct {
    char last[REF_NAME_MAX + 1U];   /* the last order done, as read at the start; "": none */
    char next[REF_NAME_MAX + 1U];   /* the one asked for */
    bool asked;
    bool updates;                   /* set after ref_maint_start(): this device takes updates */
    bool update;                    /* one is asked for: */
    char update_id[REF_NAME_MAX + 1U];
    char version[REF_NAME_MAX + 1U];
} ref_maint_t;

/* At the start: the last order done, from storage. true if this is the
 * first start since it was done. The mark that says so is then cleared,
 * which writes the record again. */
bool ref_maint_start(ref_maint_t *m, iotc_pal_t *pal);

/* Read an order, and note it if it is one to do. */
ref_order_t ref_maint_order(ref_maint_t *m, const uint8_t *order, size_t len, bool retained);

/* Before the restart: keep the order as the last one done. mark: the next
 * ref_maint_start() shall say so; false on a device that knows by itself
 * why it was reset, and is spared a write. */
iotc_status_t ref_maint_done(const ref_maint_t *m, iotc_pal_t *pal, bool mark);

/* The update asked for is handed on: keep it as the last order done. The
 * same one again is then not taken, whatever becomes of it. */
iotc_status_t ref_maint_taken(ref_maint_t *m, iotc_pal_t *pal);

/* The order's name in the log: "restart", "update", "done", "retained", "unknown" or
 * "malformed". */
const char *ref_order_name(ref_order_t o);

#endif /* REF_MAINT_H */
