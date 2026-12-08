/* The log contract's names, made from iotc_log_ids.h's lists. */
#include "iotc_log_names.h"

#include <stddef.h>
#include <string.h>

typedef struct {
    uint32_t num;
    const char *name;
} named_t;

typedef struct {
    const char *name;
    uint8_t num;
    uint8_t vocab;
} key_t_;

typedef struct {
    uint8_t vocab;
    uint32_t value;
    const char *name;
} value_t;

#define NAMED_(sym, num, name) { num, name },
#define KEY_(sym, num, name, vocab) { name, num, vocab },
#define VALUE_(vocab, value, name) { vocab, value, name },

static const named_t modules[] = { IOTC_LOG_MODULES(NAMED_) };
static const named_t events[] = { IOTC_LOG_EVENTS(NAMED_) };
static const key_t_ keys[] = { IOTC_LOG_KEYS(KEY_) };
static const value_t values[] = { IOTC_LOG_VALUES(VALUE_) };

#define COUNT_(a) (sizeof(a) / sizeof((a)[0]))

static const char *find(const named_t *t, size_t n, uint32_t num)
{
    for (size_t i = 0; i < n; i++) {
        if (t[i].num == num) {
            return t[i].name;
        }
    }
    return NULL;
}

static const key_t_ *find_key(uint8_t key)
{
    for (size_t i = 0; i < COUNT_(keys); i++) {
        if (keys[i].num == key) {
            return &keys[i];
        }
    }
    return NULL;
}

const char *iotc_log_level_name(iotc_log_level_t level)
{
    switch (level) {
    case IOTC_LOG_ERROR: return "error";
    case IOTC_LOG_WARN: return "warn";
    case IOTC_LOG_INFO: return "info";
    case IOTC_LOG_DEBUG: return "debug";
    }
    return NULL;
}

const char *iotc_log_module_name(uint8_t module)
{
    return find(modules, COUNT_(modules), module);
}

const char *iotc_log_event_name(uint16_t id)
{
    return find(events, COUNT_(events), id);
}

const char *iotc_log_key_name(uint8_t key)
{
    const key_t_ *k = find_key(key);
    return k != NULL ? k->name : NULL;
}

const char *iotc_log_value_name(uint8_t key, uint32_t value)
{
    const key_t_ *k = find_key(key);

    if (k == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < COUNT_(values); i++) {
        if (values[i].vocab == k->vocab && values[i].value == value) {
            return values[i].name;
        }
    }
    return NULL;
}

uint16_t iotc_log_event_id(const char *name)
{
    for (size_t i = 0; i < COUNT_(events); i++) {
        if (strcmp(events[i].name, name) == 0) {
            return (uint16_t)events[i].num;
        }
    }
    return 0;
}

uint8_t iotc_log_key_id(const char *name)
{
    for (size_t i = 0; i < COUNT_(keys); i++) {
        if (strcmp(keys[i].name, name) == 0) {
            return keys[i].num;
        }
    }
    return 0;
}
