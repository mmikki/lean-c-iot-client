/*
 * lean-c-iot-client: JSON. A writer for messages the device sends (REG-11),
 * and a reader on coreJSON for messages it receives (REG-12). No
 * allocation, no snprintf. docs/api-design.md, section 6.
 */
#ifndef IOTC_JSON_H
#define IOTC_JSON_H

#include "iotc_config.h"
#include "iotc_types.h"

/* --- Writing -------------------------------------------------------------- */

/* The writer's state. Its fields are private. After the first overflow it
 * writes nothing more, and iotc_json_finish() reports it, so a caller needs
 * no checks of its own. */
typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    uint8_t depth;
    uint32_t has_member;    /* bit n: the object at depth n has a member already */
    uint32_t is_array;      /* bit n: at depth n it is an array */
    bool failed;
} iotc_json_writer_t;

/* Start a message: opens the top-level object. */
void iotc_json_begin(iotc_json_writer_t *w, char *buf, size_t cap);
/* Open an object member: "key":{ */
void iotc_json_obj(iotc_json_writer_t *w, const char *key);
/* Open an array member: "key":[ . Its items are written as members are,
 * with a NULL key. NULL elsewhere, or a key in an array, is the caller's
 * bug, and the message fails. */
void iotc_json_arr(iotc_json_writer_t *w, const char *key);
/* Close the innermost object or array. */
void iotc_json_end(iotc_json_writer_t *w);
/* Members. Strings are escaped. */
void iotc_json_str(iotc_json_writer_t *w, const char *key, const char *value);
void iotc_json_strn(iotc_json_writer_t *w, const char *key, const char *value, size_t len);
void iotc_json_u32(iotc_json_writer_t *w, const char *key, uint32_t value);
void iotc_json_i32(iotc_json_writer_t *w, const char *key, int32_t value);
void iotc_json_bool(iotc_json_writer_t *w, const char *key, bool value);
/* IOTC_E_TOO_LARGE once anything hasn't fit, else IOTC_OK: to tell which
 * part of a message overflowed. */
iotc_status_t iotc_json_status(const iotc_json_writer_t *w);
/* Whether the innermost open object or array has no member yet. */
bool iotc_json_empty(const iotc_json_writer_t *w);
/* A copy of the writer is a point to go back to: assigning it back leaves
 * out what was written since, such as an object that stayed empty. */

/* Close the top-level object. IOTC_E_TOO_LARGE if anything didn't fit, or
 * IOTC_E_STATE if objects were left open. */
iotc_status_t iotc_json_finish(iotc_json_writer_t *w, size_t *len);

/* --- Reading -------------------------------------------------------------- */

/* A validated JSON value, read in place: the caller's buffer, not copied. */
typedef struct {
    const char *buf;
    size_t len;
} iotc_json_t;

typedef enum {
    IOTC_JSON_STRING,
    IOTC_JSON_NUMBER,
    IOTC_JSON_TRUE,
    IOTC_JSON_FALSE,
    IOTC_JSON_NULL,
    IOTC_JSON_OBJECT,
    IOTC_JSON_ARRAY
} iotc_json_type_t;

/* Check that buf holds one valid JSON object. IOTC_E_FORMAT if not. */
iotc_status_t iotc_json_parse(iotc_json_t *j, const char *buf, size_t len);

/* Find a value by a dotted path, such as "settings.level.reg".
 * IOTC_E_NOT_FOUND if absent, IOTC_E_FORMAT if of another type. */
iotc_status_t iotc_json_get_str(const iotc_json_t *j, const char *path,
                                const char **value, size_t *len);
iotc_status_t iotc_json_get_u32(const iotc_json_t *j, const char *path, uint32_t *value);
iotc_status_t iotc_json_get_bool(const iotc_json_t *j, const char *path, bool *value);
iotc_status_t iotc_json_get_obj(const iotc_json_t *j, const char *path, iotc_json_t *out);
/* An array, for iotc_json_items(). */
iotc_status_t iotc_json_get_arr(const iotc_json_t *j, const char *path, iotc_json_t *out);

/* Called for each member of an object, in order. A status other than
 * IOTC_OK stops the walk, and iotc_json_each() returns it. */
typedef iotc_status_t (*iotc_json_member_fn)(void *ctx, const char *key, size_t key_len,
                                             const iotc_json_t *value, iotc_json_type_t type);

/* Walk an object's members, so a handler can refuse one it doesn't know (CFG-2). */
iotc_status_t iotc_json_each(const iotc_json_t *j, iotc_json_member_fn fn, void *ctx);

/* Called for each item of an array, in order, from index 0. An item that
 * is an object can be read with the functions above. A status other than
 * IOTC_OK stops the walk, and iotc_json_items() returns it. */
typedef iotc_status_t (*iotc_json_item_fn)(void *ctx, size_t index, const iotc_json_t *value,
                                           iotc_json_type_t type);

/* Walk an array's items (iotc_json_get_arr()). IOTC_E_FORMAT for an object. */
iotc_status_t iotc_json_items(const iotc_json_t *arr, iotc_json_item_fn fn, void *ctx);

#endif /* IOTC_JSON_H */
