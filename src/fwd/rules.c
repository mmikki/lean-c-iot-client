/*
 * The forwarder's rules (rules.h): read, checked, matched, and their
 * targets built. A topic's levels are the text between '/'; a level may
 * be empty, as MQTT allows, and '+' matches it.
 */
#include <string.h>

#include "recon_cbor.h"
#include "rules.h"

/* --- Levels ------------------------------------------------------------------ */

/* A walk over a topic's or a filter's levels. */
typedef struct {
    const char *s;
    size_t len;
    size_t pos;     /* the next level's start; len + 1 once past the last */
} levels_t;

static levels_t levels(const char *s, size_t len)
{
    levels_t l = { s, len, 0 };
    return l;
}

static bool level_next(levels_t *l, const char **start, size_t *len)
{
    size_t end;

    if (l->pos > l->len) {
        return false;
    }
    end = l->pos;
    while (end < l->len && l->s[end] != '/') {
        end++;
    }
    *start = &l->s[l->pos];
    *len = end - l->pos;
    l->pos = end + 1U;
    return true;
}

static bool is(const char *level, size_t len, char c)
{
    return len == 1U && level[0] == c;
}

static bool same(const char *a, size_t a_len, const char *b, size_t b_len)
{
    return a_len == b_len && memcmp(a, b, a_len) == 0;
}

/* Whether filter matches topic (MQTT 5, 4.7). */
static bool matches(const char *filter, size_t f_len, const char *topic, size_t t_len)
{
    levels_t f = levels(filter, f_len);
    levels_t t = levels(topic, t_len);
    const char *fl;
    const char *tl;
    size_t fn;
    size_t tn;

    while (level_next(&f, &fl, &fn)) {
        if (is(fl, fn, '#')) {
            return true;   /* the rest, none included */
        }
        if (!level_next(&t, &tl, &tn) || (!is(fl, fn, '+') && !same(fl, fn, tl, tn))) {
            return false;
        }
    }
    return !level_next(&t, &tl, &tn);
}

/* Whether one topic can match both filters (FWD-9). */
static bool overlap(const char *a, size_t a_len, const char *b, size_t b_len)
{
    levels_t la = levels(a, a_len);
    levels_t lb = levels(b, b_len);
    const char *x;
    const char *y;
    size_t xn;
    size_t yn;

    for (;;) {
        bool more_a = level_next(&la, &x, &xn);
        bool more_b = level_next(&lb, &y, &yn);

        if (!more_a || !more_b) {   /* one ended: the other matches no more unless it is '#' */
            return more_a == more_b || (more_a && is(x, xn, '#')) || (more_b && is(y, yn, '#'));
        }
        if (is(x, xn, '#') || is(y, yn, '#')) {
            return true;
        }
        if (!is(x, xn, '+') && !is(y, yn, '+') && !same(x, xn, y, yn)) {
            return false;
        }
    }
}

/* --- Checks ---------------------------------------------------------------- */

/* Levels, each a non-empty literal without '+', '#', '{' or '}', or '+';
 * '#' only last (FWD-5). */
static bool filter_ok(iotc_fwd_rule_t *r)
{
    levels_t l = levels(r->from, r->from_len);
    const char *lv;
    size_t n;

    r->from_levels = 0;
    r->from_hash = false;
    while (level_next(&l, &lv, &n)) {
        if (r->from_hash || n == 0U) {
            return false;   /* a level after '#', or an empty one */
        }
        if (is(lv, n, '#')) {
            r->from_hash = true;
            continue;
        }
        if (!is(lv, n, '+') && (memchr(lv, '+', n) != NULL || memchr(lv, '#', n) != NULL ||
                                memchr(lv, '{', n) != NULL || memchr(lv, '}', n) != NULL)) {
            return false;
        }
        r->from_levels++;
    }
    return true;
}

/* A placeholder at t: {#}, or {n} with n from 1 to 99 and no leading
 * zero. Its length, or 0 if it isn't one; *level is n, or 0 for {#}. */
static size_t placeholder(const char *t, size_t len, unsigned int *level)
{
    size_t i = 1;

    *level = 0;
    if (len >= 3U && t[1] == '#' && t[2] == '}') {
        return 3;
    }
    while (i < len && i <= 2U && t[i] >= '0' && t[i] <= '9') {
        *level = *level * 10U + (unsigned int)(t[i] - '0');
        i++;
    }
    if (i == 1U || i >= len || t[i] != '}' || t[1] == '0') {
        return 0;
    }
    return i + 1U;
}

/* The template's checks (FWD-6, FWD-8), and its fixed part: each
 * placeholder as one character. *why says which failed. */
static bool template_ok(const iotc_fwd_rule_t *r, char *fixed, size_t *fixed_len, iotc_fwd_why_t *why)
{
    size_t level_len = 0;
    size_t n = 0;

    *why = IOTC_FWD_WHY_TEMPLATE;
    for (size_t i = 0; i < r->to_len;) {
        char c = r->to[i];
        unsigned int level;

        if (c == '/') {
            if (level_len == 0U) {
                return false;   /* an empty level */
            }
            level_len = 0;
            fixed[n++] = c;
            i++;
            continue;
        }
        if (c == '+' || c == '#' || c == '}') {
            return false;
        }
        if (c == '{') {
            size_t p = placeholder(&r->to[i], r->to_len - i, &level);

            if (p == 0U) {
                return false;
            }
            if (level == 0U ? !r->from_hash : level > r->from_levels) {
                *why = IOTC_FWD_WHY_PLACEHOLDER;   /* not in every topic the filter matches */
                return false;
            }
            fixed[n++] = 'x';
            i += p;
        } else {
            fixed[n++] = c;
            i++;
        }
        level_len++;
    }
    *fixed_len = n;
    return level_len != 0U;   /* no empty last level, nor an empty template */
}

/* --- Reading ------------------------------------------------------------- */

enum { HAS_NAME = 1, HAS_DIR = 2, HAS_FROM = 4, HAS_TO = 8, HAS_RETAIN = 16 };
#define HAS_REQUIRED (HAS_NAME | HAS_DIR | HAS_FROM | HAS_TO)

typedef struct {
    iotc_fwd_rules_t *r;
    iotc_fwd_rule_t *rule;          /* the one being read */
    unsigned int has;               /* the rule's members read */
    bool rules_seen;
    iotc_fwd_topic_ok_fn ok;
    void *ctx;
    iotc_fwd_why_t why;
    const char *at;                 /* the rule at fault, or NULL */
} reading_t;

/* A member's value, as either reader gives it: the checks below are the
 * same for JSON and CBOR. */
typedef enum { VAL_TEXT, VAL_TRUE, VAL_FALSE, VAL_OTHER } val_kind_t;
typedef struct {
    val_kind_t kind;
    const char *p;                  /* VAL_TEXT: its bytes, not terminated */
    size_t len;
} value_t;

/* A string copied as written: no escape, no control character. JSON's
 * reader doesn't decode escapes, so a backslash is refused in either. */
static bool copy(char *dst, size_t cap, const value_t *v, uint16_t *out_len)
{
    if (v->kind != VAL_TEXT || v->len >= cap) {
        return false;
    }
    for (size_t i = 0; i < v->len; i++) {
        if (v->p[i] == '\\' || (unsigned char)v->p[i] < 0x20U) {
            return false;
        }
    }
    memcpy(dst, v->p, v->len);
    dst[v->len] = '\0';
    if (out_len != NULL) {
        *out_len = (uint16_t)v->len;
    }
    return true;
}

static bool name_ok(const char *s)
{
    if (s[0] < 'a' || s[0] > 'z') {
        return false;
    }
    for (size_t i = 1; s[i] != '\0'; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

/* A member seen twice is refused, as is one the schema doesn't know. */
static bool member(reading_t *rd, const char *key, size_t key_len, const value_t *v)
{
    iotc_fwd_rule_t *rule = rd->rule;
    unsigned int bit;
    bool ok;

    if (same(key, key_len, "name", 4)) {
        bit = HAS_NAME;
        ok = copy(rule->name, sizeof(rule->name), v, NULL) && name_ok(rule->name);
        if (!ok) {
            rule->name[0] = '\0';
        }
    } else if (same(key, key_len, "dir", 3)) {
        char dir[5];

        bit = HAS_DIR;
        ok = copy(dir, sizeof(dir), v, NULL) && (strcmp(dir, "up") == 0 || strcmp(dir, "down") == 0);
        rule->dir = ok && dir[0] == 'd' ? IOTC_FWD_DOWN : IOTC_FWD_UP;
    } else if (same(key, key_len, "from", 4)) {
        bit = HAS_FROM;
        ok = copy(rule->from, sizeof(rule->from), v, &rule->from_len);
    } else if (same(key, key_len, "to", 2)) {
        bit = HAS_TO;
        ok = copy(rule->to, sizeof(rule->to), v, &rule->to_len);
    } else if (same(key, key_len, "retain", 6)) {
        bit = HAS_RETAIN;
        ok = v->kind == VAL_TRUE || v->kind == VAL_FALSE;
        rule->retain = v->kind == VAL_TRUE;
    } else {
        return false;
    }
    if (!ok || (rd->has & bit) != 0U) {
        return false;
    }
    rd->has |= bit;
    return true;
}

static iotc_status_t refuse(reading_t *rd, iotc_fwd_why_t why, const char *at)
{
    rd->why = why;
    rd->at = at;
    return IOTC_E_FORMAT;
}

/* The next rule's place, before its members are read. */
static iotc_status_t rule_begin(reading_t *rd)
{
    if (rd->r->n >= rd->r->max) {
        return refuse(rd, IOTC_FWD_WHY_TOO_MANY, NULL);
    }
    rd->rule = &rd->r->rules[rd->r->n];
    memset(rd->rule, 0, sizeof(*rd->rule));
    rd->has = 0;
    return IOTC_OK;
}

/* The rule, its members read (members_ok), checked alone and against the
 * ones before it: taken, or the whole set refused. */
static iotc_status_t rule_end(reading_t *rd, bool members_ok)
{
    iotc_fwd_rule_t *rule = rd->rule;
    char fixed[IOTC_FWD_PATTERN_MAX + 1U];
    size_t fixed_len = 0;
    iotc_fwd_why_t why;

    if (!members_ok || (rd->has & HAS_REQUIRED) != HAS_REQUIRED) {
        return refuse(rd, IOTC_FWD_WHY_INVALID, rule->name[0] != '\0' ? rule->name : NULL);
    }
    if (!filter_ok(rule)) {
        return refuse(rd, IOTC_FWD_WHY_FILTER, rule->name);
    }
    if (!template_ok(rule, fixed, &fixed_len, &why)) {
        return refuse(rd, why, rule->name);
    }
    if (rd->ok != NULL && !rd->ok(rd->ctx, rule->dir, fixed, fixed_len)) {
        return refuse(rd, IOTC_FWD_WHY_TOO_LONG, rule->name);
    }
    for (uint16_t i = 0; i < rd->r->n; i++) {
        const iotc_fwd_rule_t *other = &rd->r->rules[i];
        if (strcmp(other->name, rule->name) == 0) {
            return refuse(rd, IOTC_FWD_WHY_DUPLICATE, rule->name);
        }
        if (other->dir == rule->dir && overlap(other->from, other->from_len, rule->from, rule->from_len)) {
            return refuse(rd, IOTC_FWD_WHY_OVERLAP, rule->name);
        }
    }
    rd->r->n++;
    return IOTC_OK;
}

static void reading_init(reading_t *rd, iotc_fwd_rules_t *r, iotc_fwd_topic_ok_fn ok, void *ctx)
{
    memset(rd, 0, sizeof(*rd));
    rd->r = r;
    rd->ok = ok;
    rd->ctx = ctx;
    rd->why = IOTC_FWD_WHY_INVALID;
    r->n = 0;
}

static iotc_status_t reading_end(reading_t *rd, iotc_status_t s, iotc_fwd_why_t *why, const char **rule)
{
    if (s != IOTC_OK) {
        rd->r->n = 0;
        *why = rd->why;
        *rule = rd->at;
        return IOTC_E_FORMAT;
    }
    return IOTC_OK;
}

/* --- From JSON ------------------------------------------------------------- */

static iotc_status_t json_member(void *ctx, const char *key, size_t key_len, const iotc_json_t *v,
                                 iotc_json_type_t type)
{
    value_t val = { VAL_OTHER, v->buf, v->len };

    if (type == IOTC_JSON_STRING) {
        val.kind = VAL_TEXT;
    } else if (type == IOTC_JSON_TRUE || type == IOTC_JSON_FALSE) {
        val.kind = type == IOTC_JSON_TRUE ? VAL_TRUE : VAL_FALSE;
    }
    return member(ctx, key, key_len, &val) ? IOTC_OK : IOTC_E_FORMAT;
}

static iotc_status_t json_rule(void *ctx, size_t index, const iotc_json_t *v, iotc_json_type_t type)
{
    reading_t *rd = ctx;
    iotc_status_t s = rule_begin(rd);

    (void)index;
    if (s != IOTC_OK) {
        return s;
    }
    if (type != IOTC_JSON_OBJECT) {
        return refuse(rd, IOTC_FWD_WHY_INVALID, NULL);
    }
    return rule_end(rd, iotc_json_each(v, json_member, rd) == IOTC_OK);
}

static iotc_status_t json_domain_member(void *ctx, const char *key, size_t key_len, const iotc_json_t *v,
                                        iotc_json_type_t type)
{
    reading_t *rd = ctx;

    if (!same(key, key_len, "rules", 5) || type != IOTC_JSON_ARRAY || rd->rules_seen) {
        return refuse(rd, IOTC_FWD_WHY_INVALID, NULL);   /* unknown, mistyped, or twice */
    }
    rd->rules_seen = true;
    return iotc_json_items(v, json_rule, rd);
}

iotc_status_t iotc_fwd_rules_parse(iotc_fwd_rules_t *r, const iotc_json_t *fwd, iotc_fwd_topic_ok_fn ok,
                                   void *ctx, iotc_fwd_why_t *why, const char **rule)
{
    reading_t rd;
    iotc_status_t s;

    reading_init(&rd, r, ok, ctx);
    *rule = NULL;
    if (r->rules == NULL || r->max > IOTC_FWD_RULES_MAX || fwd == NULL || fwd->len == 0U || fwd->buf[0] != '{') {
        *why = IOTC_FWD_WHY_INVALID;
        return IOTC_E_FORMAT;
    }
    s = iotc_json_each(fwd, json_domain_member, &rd);
    if (s == IOTC_OK && !rd.rules_seen) {
        s = refuse(&rd, IOTC_FWD_WHY_INVALID, NULL);   /* no rules member */
    }
    return reading_end(&rd, s, why, rule);
}

/* --- From CBOR --------------------------------------------------------------- */

static value_t cbor_value(recon_span_t item)
{
    value_t val = { VAL_OTHER, NULL, 0 };
    recon_span_t text;

    if (recon_cbor_bytes(item, RECON_CBOR_TSTR, &text)) {
        val.kind = VAL_TEXT;
        val.p = (const char *)text.p;
        val.len = text.len;
    } else if (item.len != 0U && (item.p[0] == 0xf5U || item.p[0] == 0xf4U)) {
        val.kind = item.p[0] == 0xf5U ? VAL_TRUE : VAL_FALSE;
    }
    return val;
}

/* One rule: a map of its members. The name first, whatever the keys'
 * order, so that a refusal names the rule. */
static iotc_status_t cbor_rule(reading_t *rd, recon_span_t item)
{
    recon_span_t it, key, name;
    uint64_t pairs;
    bool ok;
    iotc_status_t s = rule_begin(rd);

    if (s != IOTC_OK) {
        return s;
    }
    if (!recon_cbor_map(item, &pairs, &it)) {
        return refuse(rd, IOTC_FWD_WHY_INVALID, NULL);
    }
    ok = true;
    if (recon_cbor_get(item, "name", &name)) {
        value_t v = cbor_value(name);

        ok = member(rd, "name", 4, &v);
    }
    for (uint64_t i = 0; ok && i < pairs; i++) {
        ok = recon_cbor_bytes(it, RECON_CBOR_TSTR, &key) && recon_cbor_next(&it);
        if (ok && !same((const char *)key.p, key.len, "name", 4)) {
            value_t v = cbor_value(it);

            ok = member(rd, (const char *)key.p, key.len, &v);
        }
        ok = ok && (i + 1U == pairs || recon_cbor_next(&it));
    }
    return rule_end(rd, ok);
}

/* {} or {"rules": [...]}: the empty map is the domain a new device has,
 * which the cloud hasn't configured: no rules (FWD-31). */
static iotc_status_t cbor_domain(reading_t *rd, recon_span_t content)
{
    recon_span_t it, rules, item;
    uint64_t pairs, count;
    iotc_status_t s = IOTC_OK;

    if (!recon_cbor_map(content, &pairs, &it) || pairs > 1U) {
        return refuse(rd, IOTC_FWD_WHY_INVALID, NULL);
    }
    if (pairs == 0U) {
        return IOTC_OK;
    }
    if (!recon_cbor_get(content, "rules", &rules) || !recon_cbor_array(rules, &count, &item)) {
        return refuse(rd, IOTC_FWD_WHY_INVALID, NULL);   /* unknown or mistyped */
    }
    for (uint64_t i = 0; s == IOTC_OK && i < count; i++) {
        s = cbor_rule(rd, item);
        if (s == IOTC_OK && i + 1U < count && !recon_cbor_next(&item)) {
            s = refuse(rd, IOTC_FWD_WHY_INVALID, NULL);
        }
    }
    return s;
}

iotc_status_t iotc_fwd_rules_parse_cbor(iotc_fwd_rules_t *r, const uint8_t *content, size_t len,
                                        iotc_fwd_topic_ok_fn ok, void *ctx, iotc_fwd_why_t *why, const char **rule)
{
    reading_t rd;
    recon_span_t span = { content, len };

    reading_init(&rd, r, ok, ctx);
    *rule = NULL;
    if (r->rules == NULL || r->max > IOTC_FWD_RULES_MAX || content == NULL || len == 0U) {
        *why = IOTC_FWD_WHY_INVALID;
        return IOTC_E_FORMAT;
    }
    return reading_end(&rd, cbor_domain(&rd, span), why, rule);
}

/* --- Use -------------------------------------------------------------------- */

const iotc_fwd_rule_t *iotc_fwd_rules_match(const iotc_fwd_rules_t *r, iotc_fwd_dir_t dir, const char *topic,
                                             size_t len)
{
    for (uint16_t i = 0; i < r->n; i++) {
        const iotc_fwd_rule_t *rule = &r->rules[i];
        if (rule->dir == dir && matches(rule->from, rule->from_len, topic, len)) {
            return rule;
        }
    }
    return NULL;
}

static bool put(char *out, size_t cap, size_t *n, const char *s, size_t len)
{
    if (len > cap - *n) {
        return false;
    }
    memcpy(&out[*n], s, len);
    *n += len;
    return true;
}

/* The topic's level-th level, from 1; or, for 0, what follows the first
 * skip levels: the levels '#' matched. */
static void part(const char *topic, size_t len, unsigned int level, unsigned int skip, const char **s,
                 size_t *s_len)
{
    levels_t l = levels(topic, len);
    const char *lv = topic;
    size_t n = 0;

    if (level == 0U) {
        for (unsigned int i = 0; i < skip; i++) {
            (void)level_next(&l, &lv, &n);
        }
        *s = l.pos <= len ? &topic[l.pos] : &topic[len];
        *s_len = l.pos <= len ? len - l.pos : 0U;
        return;
    }
    for (unsigned int i = 0; i < level; i++) {
        (void)level_next(&l, &lv, &n);
    }
    *s = lv;
    *s_len = n;
}

iotc_status_t iotc_fwd_rules_target(const iotc_fwd_rule_t *rule, const char *ns, size_t ns_len,
                                    const char *topic, size_t len, char *out, size_t cap, size_t *out_len)
{
    size_t n = 0;

    if (!put(out, cap, &n, ns, ns_len)) {
        return IOTC_E_TOO_LARGE;
    }
    for (size_t i = 0; i < rule->to_len;) {
        unsigned int level;
        size_t p = rule->to[i] == '{' ? placeholder(&rule->to[i], rule->to_len - i, &level) : 0U;
        const char *s = &rule->to[i];
        size_t s_len = 1;

        if (p != 0U) {
            part(topic, len, level, rule->from_levels, &s, &s_len);
            i += p;
        } else {
            i++;
        }
        if (!put(out, cap, &n, s, s_len)) {
            return IOTC_E_TOO_LARGE;
        }
    }
    *out_len = n;
    return IOTC_OK;
}
