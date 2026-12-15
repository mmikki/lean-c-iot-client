/*
 * The forwarder's rules (src/fwd/rules.c): each check and each refusal
 * (FWD-5 to FWD-9, FWD-28), matching, and building targets.
 */
#include <stdio.h>
#include <string.h>

#include "recon_cbor.h"
#include "rules.h"
#include "unity.h"

static iotc_fwd_rule_t table[IOTC_FWD_RULES_MAX];
static iotc_fwd_rules_t rules;
static iotc_fwd_why_t why;
static const char *at;
static size_t longest;              /* the fixed part the checker takes */
static char checked[IOTC_FWD_PATTERN_MAX + 1U];
static iotc_fwd_dir_t checked_dir;

static bool topic_ok(void *ctx, iotc_fwd_dir_t dir, const char *topic, size_t len)
{
    (void)ctx;
    memcpy(checked, topic, len);
    checked[len] = '\0';
    checked_dir = dir;
    return len <= longest;
}

void setUp(void)
{
    memset(table, 0, sizeof(table));
    rules.rules = table;
    rules.max = 32;
    rules.n = 0;
    why = IOTC_FWD_WHY_BUILD;
    at = NULL;
    longest = IOTC_FWD_PATTERN_MAX;
}

void tearDown(void)
{
}

/* --- The same rule set in CBOR, for the reconciled domain's reader -------------- */

static void to_cbor(recon_writer_t *w, const iotc_json_t *v, iotc_json_type_t type);

static iotc_status_t count_item(void *ctx, size_t index, const iotc_json_t *v, iotc_json_type_t type)
{
    (void)index, (void)v, (void)type;
    (*(uint64_t *)ctx)++;
    return IOTC_OK;
}

/* An object's members, to write in deterministic CBOR's key order. */
typedef struct {
    size_t n;
    struct {
        const char *key;
        size_t key_len;
        iotc_json_t v;
        iotc_json_type_t type;
    } m[8];
} members_t;

static iotc_status_t collect(void *ctx, const char *key, size_t key_len, const iotc_json_t *v, iotc_json_type_t type)
{
    members_t *ms = ctx;

    TEST_ASSERT_LESS_THAN_size_t(8, ms->n);
    ms->m[ms->n].key = key;
    ms->m[ms->n].key_len = key_len;
    ms->m[ms->n].v = *v;
    ms->m[ms->n].type = type;
    ms->n++;
    return IOTC_OK;
}

/* Short text keys sort by length, then bytewise (RFC 8949, 4.2.1). */
static bool before(const members_t *ms, size_t a, size_t b)
{
    size_t la = ms->m[a].key_len;
    size_t lb = ms->m[b].key_len;

    return la != lb ? la < lb : memcmp(ms->m[a].key, ms->m[b].key, la) < 0;
}

static void object_to_cbor(recon_writer_t *w, const iotc_json_t *v)   /* NOLINT(misc-no-recursion) */
{
    members_t ms;
    size_t order[8] = { 0 };

    ms.n = 0;
    (void)iotc_json_each(v, collect, &ms);
    for (size_t i = 0; i < ms.n; i++) {
        size_t k = i;

        order[i] = i;
        while (k > 0U && before(&ms, order[k], order[k - 1U])) {
            size_t t = order[k];
            order[k] = order[k - 1U];
            order[k - 1U] = t;
            k--;
        }
    }
    recon_w_head(w, 5, ms.n);
    for (size_t i = 0; i < ms.n; i++) {
        recon_w_bytes(w, RECON_CBOR_TSTR, (const uint8_t *)ms.m[order[i]].key, ms.m[order[i]].key_len);
        to_cbor(w, &ms.m[order[i]].v, ms.m[order[i]].type);
    }
}

static iotc_status_t item_to_cbor(void *ctx, size_t index, const iotc_json_t *v, iotc_json_type_t type)
{
    (void)index;
    to_cbor(ctx, v, type);
    return IOTC_OK;
}

/* JSON's data as deterministic CBOR, strings as written: what the JSON
 * reader takes, the CBOR one must take alike. A number that
 * isn't a small unsigned integer becomes null: the rules have none. */
static void to_cbor(recon_writer_t *w, const iotc_json_t *v, iotc_json_type_t type)   /* NOLINT(misc-no-recursion) */
{
    uint64_t n = 0;

    switch (type) {
    case IOTC_JSON_STRING:
        recon_w_bytes(w, RECON_CBOR_TSTR, (const uint8_t *)v->buf, v->len);
        break;
    case IOTC_JSON_NUMBER:
        if (v->len < 10U && strspn(v->buf, "0123456789") >= v->len) {
            for (size_t i = 0; i < v->len; i++) {
                n = n * 10U + (uint64_t)(v->buf[i] - '0');
            }
            recon_w_uint(w, n);
        } else {
            recon_w_head(w, 7, 22);
        }
        break;
    case IOTC_JSON_TRUE:
    case IOTC_JSON_FALSE:
        recon_w_bool(w, type == IOTC_JSON_TRUE);
        break;
    case IOTC_JSON_OBJECT:
        object_to_cbor(w, v);
        break;
    case IOTC_JSON_ARRAY:
        (void)iotc_json_items(v, count_item, &n);
        recon_w_head(w, 4, n);
        (void)iotc_json_items(v, item_to_cbor, w);
        break;
    default:
        recon_w_head(w, 7, 22);   /* null */
        break;
    }
}

static iotc_status_t parse_cbor(const iotc_json_t *j)
{
    static uint8_t cbor[16384];
    recon_writer_t w;

    recon_w_init(&w, cbor, sizeof(cbor));
    to_cbor(&w, j, IOTC_JSON_OBJECT);
    TEST_ASSERT_TRUE(w.ok);
    return iotc_fwd_rules_parse_cbor(&rules, cbor, w.len, topic_ok, NULL, &why, &at);
}

/* The rule set read from JSON, and from the same in CBOR, which must
 * agree: the result, the reason, the rule at fault, and the rules taken. */
static iotc_status_t parse(const char *text)
{
    static iotc_fwd_rule_t from_cbor[IOTC_FWD_RULES_MAX];
    iotc_json_t j;
    iotc_status_t s;
    iotc_fwd_why_t cbor_why;
    char cbor_at[IOTC_FWD_NAME_MAX + 2U];
    uint16_t cbor_n;

    TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, iotc_json_parse(&j, text, strlen(text)), text);
    s = parse_cbor(&j);
    cbor_why = why;
    cbor_n = rules.n;
    (void)snprintf(cbor_at, sizeof(cbor_at), "%s", at != NULL ? at : "-");   /* "-": no rule, not a name */
    memcpy(from_cbor, table, sizeof(table));
    memset(table, 0, sizeof(table));

    TEST_ASSERT_EQUAL_INT_MESSAGE(s, iotc_fwd_rules_parse(&rules, &j, topic_ok, NULL, &why, &at), text);
    if (s != IOTC_OK) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(cbor_why, why, text);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(cbor_at, at != NULL ? at : "-", text);
    }
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(cbor_n, rules.n, text);
    if (rules.n != 0U) {
        TEST_ASSERT_EQUAL_MEMORY_MESSAGE(from_cbor, table, sizeof(table[0]) * rules.n, text);
    }
    return s;
}

/* A rule set of one rule. */
static iotc_status_t one(const char *dir, const char *from, const char *to)
{
    static char text[1024];

    (void)snprintf(text, sizeof(text), "{\"rules\":[{\"name\":\"r\",\"dir\":\"%s\",\"from\":\"%s\",\"to\":\"%s\"}]}",
                   dir, from, to);
    return parse(text);
}

/* Two rules of a direction. */
static iotc_status_t two(const char *from_a, const char *from_b)
{
    static char text[1024];

    (void)snprintf(text, sizeof(text),
                   "{\"rules\":[{\"name\":\"a\",\"dir\":\"up\",\"from\":\"%s\",\"to\":\"x\"},"
                   "{\"name\":\"b\",\"dir\":\"up\",\"from\":\"%s\",\"to\":\"y\"}]}",
                   from_a, from_b);
    return parse(text);
}

static void refused(iotc_status_t s, iotc_fwd_why_t expected, const char *rule)
{
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, s);
    TEST_ASSERT_EQUAL_INT(expected, why);
    TEST_ASSERT_EQUAL_UINT16(0, rules.n);   /* nothing of a refused set counts */
    if (rule == NULL) {
        TEST_ASSERT_NULL(at);
    } else {
        TEST_ASSERT_EQUAL_STRING(rule, at);
    }
}

static const char EXAMPLE[] =
    "{\"rules\":["
    "{\"name\":\"telemetry\",\"dir\":\"up\",\"from\":\"sensors/+/data\",\"to\":\"telemetry/{2}\"},"
    "{\"name\":\"stats\",\"dir\":\"up\",\"from\":\"stats/#\",\"to\":\"stats/{#}\",\"retain\":true},"
    "{\"name\":\"commands\",\"dir\":\"down\",\"from\":\"cmd/#\",\"to\":\"actuators/{#}\"}]}";

/* --- Reading ---------------------------------------------------------------- */

static void test_the_schemas_example_is_read(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse(EXAMPLE));
    TEST_ASSERT_EQUAL_UINT16(3, rules.n);
    TEST_ASSERT_EQUAL_STRING("telemetry", table[0].name);
    TEST_ASSERT_EQUAL_INT(IOTC_FWD_UP, table[0].dir);
    TEST_ASSERT_EQUAL_STRING("sensors/+/data", table[0].from);
    TEST_ASSERT_EQUAL_UINT8(3, table[0].from_levels);
    TEST_ASSERT_FALSE(table[0].from_hash);
    TEST_ASSERT_FALSE(table[0].retain);
    TEST_ASSERT_TRUE(table[1].retain);
    TEST_ASSERT_TRUE(table[1].from_hash);
    TEST_ASSERT_EQUAL_UINT8(1, table[1].from_levels);
    TEST_ASSERT_EQUAL_INT(IOTC_FWD_DOWN, table[2].dir);
    TEST_ASSERT_EQUAL_STRING("actuators/{#}", table[2].to);
}

static void test_an_empty_list_turns_forwarding_off(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse("{\"rules\":[]}"));
    TEST_ASSERT_EQUAL_UINT16(0, rules.n);
    TEST_ASSERT_NULL(iotc_fwd_rules_match(&rules, IOTC_FWD_UP, "a", 1));
}

static void test_retain_false_is_as_retain_left_out(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse("{\"rules\":[{\"name\":\"r\",\"dir\":\"up\",\"from\":\"a\",\"to\":\"b\","
                                         "\"retain\":false}]}"));
    TEST_ASSERT_EQUAL_UINT16(1, rules.n);
    TEST_ASSERT_FALSE(table[0].retain);
}

static void test_the_fixed_part_is_checked_with_placeholders_as_one_character(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, one("down", "a/+/#", "x/{2}-{1}/{#}"));
    TEST_ASSERT_EQUAL_STRING("x/x-x/x", checked);
    TEST_ASSERT_EQUAL_INT(IOTC_FWD_DOWN, checked_dir);
    longest = 6;
    refused(one("down", "a/+/#", "x/{2}-{1}/{#}"), IOTC_FWD_WHY_TOO_LONG, "r");
}

/* --- Refusals: the schema's ------------------------------------------------------ */

static void test_a_domain_not_as_the_schema_has_it_is_refused(void)
{
    iotc_json_t j;

    /* In JSON, the rules are required; in CBOR, the empty map is a domain
     * the cloud hasn't configured: no rules (FWD-31). */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_parse(&j, "{}", 2));
    refused(iotc_fwd_rules_parse(&rules, &j, topic_ok, NULL, &why, &at), IOTC_FWD_WHY_INVALID, NULL);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse_cbor(&j));
    TEST_ASSERT_EQUAL_UINT16(0, rules.n);
    refused(parse("{\"rules\":{}}"), IOTC_FWD_WHY_INVALID, NULL);
    refused(parse("{\"rules\":[],\"more\":1}"), IOTC_FWD_WHY_INVALID, NULL);
    refused(parse("{\"rules\":[],\"rules\":[]}"), IOTC_FWD_WHY_INVALID, NULL);
    refused(parse("{\"rules\":[1]}"), IOTC_FWD_WHY_INVALID, NULL);
    refused(parse("{\"rules\":[[]]}"), IOTC_FWD_WHY_INVALID, NULL);
}

static void test_a_cbor_content_not_a_rule_set_is_refused(void)
{
    static const uint8_t not_a_map[] = { 0x80 };   /* [] */
    static const uint8_t cut_short[] = { 0xa1, 0x65, 'r', 'u', 'l', 'e', 's', 0x81 };   /* {"rules": [ */
    static const uint8_t other[] = { 0xa1, 0x64, 'm', 'o', 'r', 'e', 0x01 };   /* {"more": 1} */
    static const uint8_t rule_not_a_map[] = { 0xa1, 0x65, 'r', 'u', 'l', 'e', 's', 0x81, 0x01 };   /* {"rules": [1]} */

    refused(iotc_fwd_rules_parse_cbor(&rules, not_a_map, sizeof(not_a_map), topic_ok, NULL, &why, &at),
            IOTC_FWD_WHY_INVALID, NULL);
    refused(iotc_fwd_rules_parse_cbor(&rules, cut_short, sizeof(cut_short), topic_ok, NULL, &why, &at),
            IOTC_FWD_WHY_INVALID, NULL);
    refused(iotc_fwd_rules_parse_cbor(&rules, other, sizeof(other), topic_ok, NULL, &why, &at),
            IOTC_FWD_WHY_INVALID, NULL);
    refused(iotc_fwd_rules_parse_cbor(&rules, rule_not_a_map, sizeof(rule_not_a_map), topic_ok, NULL, &why, &at),
            IOTC_FWD_WHY_INVALID, NULL);
    refused(iotc_fwd_rules_parse_cbor(&rules, NULL, 0, topic_ok, NULL, &why, &at), IOTC_FWD_WHY_INVALID, NULL);
}

/* {"rules": [{"to": "b", "dir": "up", "from": "a", "name": "r"}...]}: a rule's
 * members in CBOR, for the cuts below. */
#define CBOR_RULE 0xa4, 0x62, 't', 'o', 0x61, 'b', 0x63, 'd', 'i', 'r', 0x62, 'u', 'p', \
                  0x64, 'f', 'r', 'o', 'm', 0x61, 'a', 0x64, 'n', 'a', 'm', 'e', 0x61, 'r'

static void test_cbor_cut_short_or_mistyped_inside_is_refused(void)
{
    static const uint8_t key_not_text[] = { 0xa1, 0x65, 'r', 'u', 'l', 'e', 's', 0x81, 0xa1, 0x01, 0x01 };
    static const uint8_t pair_missing[] = { 0xa1, 0x65, 'r', 'u', 'l', 'e', 's', 0x81, 0xa2, 0x62, 't', 'o', 0x61,
                                            'b' };
    static const uint8_t rule_missing[] = { 0xa1, 0x65, 'r', 'u', 'l', 'e', 's', 0x82, CBOR_RULE };
    static const uint8_t one_rule[] = { 0xa1, 0x65, 'r', 'u', 'l', 'e', 's', 0x81, CBOR_RULE };
    iotc_fwd_rule_t none;
    iotc_fwd_rules_t empty = { NULL, 1, 0 };
    iotc_fwd_rules_t too_large = { &none, IOTC_FWD_RULES_MAX + 1U, 0 };

    refused(iotc_fwd_rules_parse_cbor(&rules, key_not_text, sizeof(key_not_text), topic_ok, NULL, &why, &at),
            IOTC_FWD_WHY_INVALID, NULL);
    refused(iotc_fwd_rules_parse_cbor(&rules, pair_missing, sizeof(pair_missing), topic_ok, NULL, &why, &at),
            IOTC_FWD_WHY_INVALID, NULL);
    refused(iotc_fwd_rules_parse_cbor(&rules, rule_missing, sizeof(rule_missing), topic_ok, NULL, &why, &at),
            IOTC_FWD_WHY_INVALID, NULL);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_fwd_rules_parse_cbor(&rules, one_rule, sizeof(one_rule), topic_ok, NULL,
                                                             &why, &at));
    TEST_ASSERT_EQUAL_UINT16(1, rules.n);
    /* What can't be read at all. */
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_fwd_rules_parse_cbor(&empty, one_rule, sizeof(one_rule), topic_ok,
                                                                   NULL, &why, &at));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_fwd_rules_parse_cbor(&too_large, one_rule, sizeof(one_rule),
                                                                   topic_ok, NULL, &why, &at));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_fwd_rules_parse_cbor(&rules, one_rule, 0, topic_ok, NULL, &why, &at));
}

static void test_a_rule_not_as_the_schema_has_it_is_refused_by_name(void)
{
    refused(parse("{\"rules\":[{\"name\":\"r\",\"dir\":\"up\",\"from\":\"a\"}]}"), IOTC_FWD_WHY_INVALID, "r");
    refused(parse("{\"rules\":[{\"dir\":\"up\",\"from\":\"a\",\"to\":\"b\"}]}"), IOTC_FWD_WHY_INVALID, NULL);
    refused(one("sideways", "a", "b"), IOTC_FWD_WHY_INVALID, "r");
    refused(parse("{\"rules\":[{\"name\":\"r\",\"dir\":\"up\",\"from\":\"a\",\"to\":\"b\",\"retain\":1}]}"),
            IOTC_FWD_WHY_INVALID, "r");
    refused(parse("{\"rules\":[{\"name\":\"r\",\"dir\":\"up\",\"from\":\"a\",\"to\":\"b\",\"qos\":1}]}"),
            IOTC_FWD_WHY_INVALID, "r");
    refused(parse("{\"rules\":[{\"name\":\"r\",\"dir\":\"up\",\"dir\":\"down\",\"from\":\"a\",\"to\":\"b\"}]}"),
            IOTC_FWD_WHY_INVALID, "r");
    refused(parse("{\"rules\":[{\"name\":\"r\",\"dir\":\"up\",\"from\":7,\"to\":\"b\"}]}"), IOTC_FWD_WHY_INVALID,
            "r");
}

static void test_names_are_as_the_schemas_pattern(void)
{
    static const char *const bad[] = { "Telemetry", "1st", "-x", "a b", "a.b", "",
                                       "abcdefghijklmnopqrstuvwxyz0123456" };   /* 33 */
    char text[256];

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        (void)snprintf(text, sizeof(text), "{\"rules\":[{\"name\":\"%s\",\"dir\":\"up\",\"from\":\"a\",\"to\":\"b\"}]}",
                       bad[i]);
        refused(parse(text), IOTC_FWD_WHY_INVALID, NULL);
    }
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse("{\"rules\":[{\"name\":\"abcdefghijklmnopqrstuvwxyz012345\","
                                         "\"dir\":\"up\",\"from\":\"a\",\"to\":\"b\"},"
                                         "{\"name\":\"a_b-9\",\"dir\":\"up\",\"from\":\"c\",\"to\":\"b\"}]}"));
}

static void test_escapes_and_overlong_strings_are_refused(void)
{
    char from[IOTC_FWD_PATTERN_MAX + 2U];

    refused(one("up", "a\\\\b", "b"), IOTC_FWD_WHY_INVALID, "r");
    refused(one("up", "a\\u0041", "b"), IOTC_FWD_WHY_INVALID, "r");
    refused(one("up", "a", "b\\/c"), IOTC_FWD_WHY_INVALID, "r");
    memset(from, 'f', sizeof(from) - 1U);
    from[sizeof(from) - 1U] = '\0';   /* 257 */
    refused(one("up", from, "b"), IOTC_FWD_WHY_INVALID, "r");
    from[sizeof(from) - 2U] = '\0';   /* 256 */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, one("up", from, "b"));
}

static void test_more_rules_than_max_rules_are_refused(void)
{
    rules.max = 2;
    refused(parse(EXAMPLE), IOTC_FWD_WHY_TOO_MANY, NULL);
    rules.max = 3;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse(EXAMPLE));
}

static void test_two_rules_of_one_name_are_refused(void)
{
    refused(parse("{\"rules\":[{\"name\":\"r\",\"dir\":\"up\",\"from\":\"a\",\"to\":\"b\"},"
                  "{\"name\":\"r\",\"dir\":\"down\",\"from\":\"a\",\"to\":\"b\"}]}"),
            IOTC_FWD_WHY_DUPLICATE, "r");
}

/* --- Refusals: filters and templates ----------------------------------------------- */

static void test_filters_must_be_well_formed(void)
{
    static const char *const bad[] = { "", "a//b", "/a", "a/", "a/#/b", "#/a", "a+/b", "a/b#", "a/{1}", "a}" };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        refused(one("up", bad[i], "x"), IOTC_FWD_WHY_FILTER, "r");
    }
    TEST_ASSERT_EQUAL_INT(IOTC_OK, one("up", "+", "x"));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, one("up", "#", "x"));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, one("up", "+/+/#", "x"));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, one("up", "caf\xc3\xa9/x", "y"));   /* UTF-8 */
}

static void test_templates_must_be_well_formed(void)
{
    static const char *const bad[] = { "", "a//b", "/a", "a/", "a/+", "a/#", "{0}", "{01}", "{100}",
                                       "{x}", "{}", "{1", "a}", "{#", "{ 1}" };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        refused(one("up", "a/b/c/+/+/+/+/+/+/+/#", bad[i]), IOTC_FWD_WHY_TEMPLATE, "r");
    }
    TEST_ASSERT_EQUAL_INT(IOTC_OK, one("up", "a/b/c/+/+/+/+/+/+/+/#", "{1}{2}/x{10}y/{#}"));
}

static void test_a_placeholder_must_be_in_every_topic_the_filter_matches(void)
{
    refused(one("up", "a/+", "{3}"), IOTC_FWD_WHY_PLACEHOLDER, "r");
    refused(one("up", "a/+", "{#}"), IOTC_FWD_WHY_PLACEHOLDER, "r");   /* no '#' */
    refused(one("up", "a/#", "{2}"), IOTC_FWD_WHY_PLACEHOLDER, "r");   /* '#' may match no level */
    refused(one("up", "#", "{1}"), IOTC_FWD_WHY_PLACEHOLDER, "r");
    TEST_ASSERT_EQUAL_INT(IOTC_OK, one("up", "a/+", "{2}/{1}"));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, one("up", "#", "all/{#}"));
}

/* --- Overlap (FWD-9) ----------------------------------------------------------- */

static void test_filters_that_one_topic_can_match_overlap(void)
{
    static const char *const pairs[][2] = {
        { "a", "a" }, { "a/+", "a/b" }, { "+/b", "a/+" }, { "a/#", "a" }, { "a/#", "a/b/c" },
        { "#", "x/y" }, { "+/#", "a" }, { "a/+/c", "+/b/#" },
    };

    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        refused(two(pairs[i][0], pairs[i][1]), IOTC_FWD_WHY_OVERLAP, "b");
        refused(two(pairs[i][1], pairs[i][0]), IOTC_FWD_WHY_OVERLAP, "b");
    }
}

static void test_filters_that_no_topic_can_match_both_dont(void)
{
    static const char *const pairs[][2] = {
        { "a", "b" }, { "a/b", "a/c" }, { "a/+", "a/+/c" }, { "a", "a/b" }, { "a/+", "a" },
        { "+", "a/b" }, { "a/b/#", "a/c/#" }, { "+/+", "a/b/c" },
    };

    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, two(pairs[i][0], pairs[i][1]), pairs[i][0]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, two(pairs[i][1], pairs[i][0]), pairs[i][1]);
    }
}

static void test_directions_dont_overlap_each_other(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse("{\"rules\":[{\"name\":\"u\",\"dir\":\"up\",\"from\":\"#\",\"to\":\"{#}\"},"
                                         "{\"name\":\"d\",\"dir\":\"down\",\"from\":\"#\",\"to\":\"{#}\"}]}"));
}

/* --- Matching and targets ------------------------------------------------------- */

static void match_is(iotc_fwd_dir_t dir, const char *topic, const char *name)
{
    const iotc_fwd_rule_t *r = iotc_fwd_rules_match(&rules, dir, topic, strlen(topic));

    if (name == NULL) {
        TEST_ASSERT_NULL_MESSAGE(r, topic);
    } else {
        TEST_ASSERT_NOT_NULL_MESSAGE(r, topic);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(name, r != NULL ? r->name : "", topic);
    }
}

static void test_a_topic_finds_its_rule(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse(EXAMPLE));
    match_is(IOTC_FWD_UP, "sensors/7/data", "telemetry");
    match_is(IOTC_FWD_UP, "sensors//data", "telemetry");   /* '+' matches an empty level */
    match_is(IOTC_FWD_UP, "sensors/7/data/x", NULL);
    match_is(IOTC_FWD_UP, "sensors/7", NULL);
    match_is(IOTC_FWD_UP, "stats", "stats");                /* '#' matches no level too */
    match_is(IOTC_FWD_UP, "stats/a/b", "stats");
    match_is(IOTC_FWD_UP, "statsx", NULL);
    match_is(IOTC_FWD_UP, "cmd/x", NULL);                   /* a down rule */
    match_is(IOTC_FWD_DOWN, "cmd/valve/open", "commands");
    match_is(IOTC_FWD_DOWN, "", NULL);
}

static void target_is(const char *topic, const char *ns, const char *expected)
{
    const iotc_fwd_rule_t *r = iotc_fwd_rules_match(&rules, IOTC_FWD_UP, topic, strlen(topic));
    char out[64];
    size_t n = 0;

    if (r == NULL) {
        r = iotc_fwd_rules_match(&rules, IOTC_FWD_DOWN, topic, strlen(topic));
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(r, topic);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_fwd_rules_target(r, ns, strlen(ns), topic, strlen(topic), out, sizeof(out), &n));
    out[n] = '\0';
    TEST_ASSERT_EQUAL_STRING(expected, out);
}

static void test_targets_fill_the_placeholders(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse(EXAMPLE));
    target_is("sensors/7/data", "d2c/SX100-000300/fwd/", "d2c/SX100-000300/fwd/telemetry/7");
    target_is("stats/a/b", "d2c/S/fwd/", "d2c/S/fwd/stats/a/b");
    target_is("stats", "d2c/S/fwd/", "d2c/S/fwd/stats/");   /* {#} of no level: the caller checks the topic */
    target_is("cmd/valve/open", "cloud/in/", "cloud/in/actuators/valve/open");

    TEST_ASSERT_EQUAL_INT(IOTC_OK, one("up", "+/+/#", "{2}.{1}/{#}/end"));
    target_is("a/b/c/d", "", "b.a/c/d/end");
    target_is("a/b", "", "b.a//end");
    target_is("/b", "", "b.//end");   /* an empty first level, and {#} of none */
}

static void test_a_target_too_large_for_its_buffer(void)
{
    const iotc_fwd_rule_t *r;
    char out[16];
    size_t n = 0;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse(EXAMPLE));
    r = iotc_fwd_rules_match(&rules, IOTC_FWD_UP, "sensors/7/data", 14);
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_fwd_rules_target(r, "d2c/SX100/fwd/", 14, "sensors/7/data", 14, out,
                                                                  sizeof(out), &n));
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_fwd_rules_target(r, "0123456789abcdefg", 17, "sensors/7/data", 14,
                                                                  out, sizeof(out), &n));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_fwd_rules_target(r, "d2c/", 4, "sensors/7/data", 14, out, sizeof(out), &n));
    TEST_ASSERT_EQUAL_size_t(15, n);   /* d2c/telemetry/7: exactly 15 of 16 */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_schemas_example_is_read);
    RUN_TEST(test_an_empty_list_turns_forwarding_off);
    RUN_TEST(test_retain_false_is_as_retain_left_out);
    RUN_TEST(test_the_fixed_part_is_checked_with_placeholders_as_one_character);
    RUN_TEST(test_a_domain_not_as_the_schema_has_it_is_refused);
    RUN_TEST(test_a_cbor_content_not_a_rule_set_is_refused);
    RUN_TEST(test_cbor_cut_short_or_mistyped_inside_is_refused);
    RUN_TEST(test_a_rule_not_as_the_schema_has_it_is_refused_by_name);
    RUN_TEST(test_names_are_as_the_schemas_pattern);
    RUN_TEST(test_escapes_and_overlong_strings_are_refused);
    RUN_TEST(test_more_rules_than_max_rules_are_refused);
    RUN_TEST(test_two_rules_of_one_name_are_refused);
    RUN_TEST(test_filters_must_be_well_formed);
    RUN_TEST(test_templates_must_be_well_formed);
    RUN_TEST(test_a_placeholder_must_be_in_every_topic_the_filter_matches);
    RUN_TEST(test_filters_that_one_topic_can_match_overlap);
    RUN_TEST(test_filters_that_no_topic_can_match_both_dont);
    RUN_TEST(test_directions_dont_overlap_each_other);
    RUN_TEST(test_a_topic_finds_its_rule);
    RUN_TEST(test_targets_fill_the_placeholders);
    RUN_TEST(test_a_target_too_large_for_its_buffer);
    return UNITY_END();
}
