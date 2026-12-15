/*
 * The forwarder's rules (FWD-5 to FWD-10, FWD-28; architecture section
 * 11.5): read from the `fwd` domain's JSON, or its reconciled CBOR, and
 * checked whole, then used to find a message's rule and build its target
 * topic.
 *
 * Topics here are below their namespaces: the caller strips the source
 * namespace before iotc_fwd_rules_match(), and gives the target's to
 * iotc_fwd_rules_target(). No I/O, no allocation: a rule set is the
 * caller's memory, so the forwarder keeps two, the one in use and the
 * one being checked, and swaps them between two messages (FWD-29).
 */
#ifndef IOTC_FWD_RULES_H
#define IOTC_FWD_RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "iotc/iotc_fwd.h"
#include "iotc/iotc_json.h"

#define IOTC_FWD_NAME_MAX 32U       /* as the schema's pattern */
#define IOTC_FWD_PATTERN_MAX 256U   /* a filter's or template's bytes, as the schema's maxLength */
#define IOTC_FWD_RULES_MAX 64U      /* as the schema's maxItems */
#define IOTC_FWD_PLACEHOLDER_MAX 99U

typedef struct {
    iotc_fwd_dir_t dir;
    uint16_t from_len;
    uint16_t to_len;
    uint8_t from_levels;            /* the filter's levels before any '#' */
    bool from_hash;                 /* the filter ends with '#' */
    bool retain;                    /* forward the retain flag (FWD-12) */
    char name[IOTC_FWD_NAME_MAX + 1U];
    char from[IOTC_FWD_PATTERN_MAX + 1U];
    char to[IOTC_FWD_PATTERN_MAX + 1U];
} iotc_fwd_rule_t;

typedef struct {
    iotc_fwd_rule_t *rules;         /* the caller's: max of them */
    uint16_t max;                   /* the integrator's max_rules (FWD-26), at most IOTC_FWD_RULES_MAX */
    uint16_t n;
} iotc_fwd_rules_t;

/* Whether a target's fixed part fits the target side's limits (FWD-8):
 * topic is the template below its namespace, with each placeholder as one
 * character, so the caller adds the namespace and checks it as a topic
 * name, such as against the cloud profile (MQTT-10). */
typedef bool (*iotc_fwd_topic_ok_fn)(void *ctx, iotc_fwd_dir_t dir, const char *topic, size_t len);

/* Read and check a rule set, the `fwd` domain's settings, into r, whole
 * (FWD-28). IOTC_OK, or IOTC_E_FORMAT with *why and, when one rule is at
 * fault, *rule: its name, valid while r is, or NULL. On a refusal r holds
 * an unfinished set: keep using the other one. Strings are taken as
 * written: one with a JSON escape is refused, as the reader doesn't
 * decode escapes. */
iotc_status_t iotc_fwd_rules_parse(iotc_fwd_rules_t *r, const iotc_json_t *fwd, iotc_fwd_topic_ok_fn ok,
                                   void *ctx, iotc_fwd_why_t *why, const char **rule);

/* The same from the reconciled `fwd` domain's content, deterministic CBOR
 * (api/schemas/recon/domains/fwd.schema.json), with the same checks. The
 * empty map, the content of a domain the cloud hasn't configured, is no
 * rules (FWD-31). */
iotc_status_t iotc_fwd_rules_parse_cbor(iotc_fwd_rules_t *r, const uint8_t *content, size_t len,
                                        iotc_fwd_topic_ok_fn ok, void *ctx, iotc_fwd_why_t *why, const char **rule);

/* The rule of a direction whose filter matches topic, or NULL: at most
 * one can (FWD-9). */
const iotc_fwd_rule_t *iotc_fwd_rules_match(const iotc_fwd_rules_t *r, iotc_fwd_dir_t dir, const char *topic,
                                             size_t len);

/* The target for a topic that rule matched: ns, then the template with
 * {n} as topic's n-th level and {#} as the levels the filter's '#'
 * matched, possibly none. Into out, not terminated. IOTC_E_TOO_LARGE if
 * it doesn't fit cap: the caller checks the result as a topic, and drops
 * the message if it isn't one (FWD-8). */
iotc_status_t iotc_fwd_rules_target(const iotc_fwd_rule_t *rule, const char *ns, size_t ns_len,
                                    const char *topic, size_t len, char *out, size_t cap, size_t *out_len);

#endif /* IOTC_FWD_RULES_H */
