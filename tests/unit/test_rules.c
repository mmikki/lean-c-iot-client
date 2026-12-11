/*
 * The forwarder's rules (src/fwd/rules.c): each check and each refusal
 * (FWD-5 to FWD-9, FWD-28), matching, and building targets.
 */
#include <stdio.h>
#include <string.h>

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

static iotc_status_t parse(const char *text)
{
    iotc_json_t j;

    TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, iotc_json_parse(&j, text, strlen(text)), text);
    return iotc_fwd_rules_parse(&rules, &j, topic_ok, NULL, &why, &at);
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
    refused(parse("{}"), IOTC_FWD_WHY_INVALID, NULL);
    refused(parse("{\"rules\":{}}"), IOTC_FWD_WHY_INVALID, NULL);
    refused(parse("{\"rules\":[],\"more\":1}"), IOTC_FWD_WHY_INVALID, NULL);
    refused(parse("{\"rules\":[],\"rules\":[]}"), IOTC_FWD_WHY_INVALID, NULL);
    refused(parse("{\"rules\":[1]}"), IOTC_FWD_WHY_INVALID, NULL);
    refused(parse("{\"rules\":[[]]}"), IOTC_FWD_WHY_INVALID, NULL);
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
    RUN_TEST(test_the_fixed_part_is_checked_with_placeholders_as_one_character);
    RUN_TEST(test_a_domain_not_as_the_schema_has_it_is_refused);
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
