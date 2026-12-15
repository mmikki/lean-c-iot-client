/*
 * The forwarder's rules (src/fwd/rules.c) under libFuzzer (SEC-1). The
 * input is a rule set, as the cloud's `fwd` domain sends it, then topics
 * to match, one per line:
 *
 *   {"rules":[...]}\ntopic\ntopic...
 *
 * Beyond the sanitizers, it checks what the checks promise: no topic
 * matches two rules of a direction (FWD-9), and a target holds no
 * wildcard, as no template or topic does.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "rules.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static iotc_fwd_rule_t table[IOTC_FWD_RULES_MAX];

static void check(int ok)
{
    if (!ok) {
        __builtin_trap();
    }
}

/* As the cloud profile might: a fixed part of at most 64 bytes. */
static bool topic_ok(void *ctx, iotc_fwd_dir_t dir, const char *topic, size_t len)
{
    (void)ctx;
    (void)dir;
    (void)topic;
    return len <= 64U;
}

static void use(const iotc_fwd_rules_t *r, const char *topic, size_t len)
{
    static const char ns[] = "d2c/SX100-000300/fwd/";
    char out[sizeof(ns) + (size_t)4 * IOTC_FWD_PATTERN_MAX];

    if (memchr(topic, '+', len) != NULL || memchr(topic, '#', len) != NULL) {
        return;   /* not a topic name: the brokers don't send one */
    }
    for (int d = IOTC_FWD_UP; d <= IOTC_FWD_DOWN; d++) {
        const iotc_fwd_rule_t *rule = iotc_fwd_rules_match(r, (iotc_fwd_dir_t)d, topic, len);
        unsigned int matching = 0;
        size_t n = 0;

        for (uint16_t i = 0; i < r->n; i++) {   /* each rule alone */
            iotc_fwd_rules_t one = { &table[i], 1, 1 };
            matching += iotc_fwd_rules_match(&one, (iotc_fwd_dir_t)d, topic, len) != NULL ? 1U : 0U;
        }
        check(matching == (rule != NULL ? 1U : 0U));
        if (rule == NULL) {
            continue;
        }
        if (iotc_fwd_rules_target(rule, ns, sizeof(ns) - 1U, topic, len, out, sizeof(out), &n) == IOTC_OK) {
            check(n >= sizeof(ns) - 1U && memcmp(out, ns, sizeof(ns) - 1U) == 0);
            check(memchr(out, '+', n) == NULL && memchr(out, '#', n) == NULL);
        }
        (void)iotc_fwd_rules_target(rule, ns, sizeof(ns) - 1U, topic, len, out, 24, &n);   /* too small, often */
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    const char *text = (const char *)data;
    const char *nl = memchr(text, '\n', size);
    size_t json_len = nl != NULL ? (size_t)(nl - text) : size;
    iotc_fwd_rules_t r = { table, 32, 0 };
    iotc_fwd_why_t why;
    const char *rule = NULL;
    iotc_json_t j;
    size_t at;

    /* The input as the reconciled domain's CBOR, too: refused whole, or
     * rules within the table (the walk is bounded by the input). */
    if (iotc_fwd_rules_parse_cbor(&r, data, size, topic_ok, NULL, &why, &rule) != IOTC_OK) {
        check(r.n == 0U && why <= IOTC_FWD_WHY_BUILD);
        check(rule == NULL || (rule >= (const char *)table && rule < (const char *)(table + IOTC_FWD_RULES_MAX)));
    } else {
        check(r.n <= r.max);
    }
    rule = NULL;
    if (iotc_json_parse(&j, text, json_len) != IOTC_OK) {
        return 0;
    }
    if (iotc_fwd_rules_parse(&r, &j, topic_ok, NULL, &why, &rule) != IOTC_OK) {
        check(r.n == 0U && why <= IOTC_FWD_WHY_BUILD);
        check(rule == NULL || (rule >= (const char *)table && rule < (const char *)(table + IOTC_FWD_RULES_MAX)));
        return 0;
    }
    at = json_len + 1U;
    while (at <= size) {
        const char *t = &text[at];
        const char *end = memchr(t, '\n', size - at);
        size_t len = end != NULL ? (size_t)(end - t) : size - at;

        use(&r, t, len);
        at += len + 1U;
    }
    return 0;
}
