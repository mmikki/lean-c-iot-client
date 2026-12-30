/*
 * A site gateway's two domains (app/linux/ref_site.h): what their checks take
 * and refuse, and the files. The contents are written here as JSON, with the
 * keys in deterministic CBOR's order: the shorter first.
 */
#include "ref_site.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "recon_cbor.h"
#include "unity.h"

static uint8_t content[8192];
static size_t len;
static char json[16384];

void setUp(void)
{
}

void tearDown(void)
{
}

/* One string, number, true or false; what follows it. */
static const char *scalar(const char *s, recon_writer_t *w)
{
    char *end;

    if (*s == '"') {
        const char *const quote = strchr(s + 1, '"');

        if (quote == NULL) {
            TEST_FAIL_MESSAGE(s);
            return s + strlen(s);
        }
        recon_w_bytes(w, RECON_CBOR_TSTR, (const uint8_t *)s + 1, (size_t)(quote - s - 1));
        return quote + 1;
    }
    if (*s == 't' || *s == 'f') {
        recon_w_bool(w, *s == 't');
        return s + (*s == 't' ? 4 : 5);
    }
    recon_w_uint(w, strtoull(s, &end, 10));
    TEST_ASSERT_TRUE(end != s);
    return end;
}

/* text, JSON without spaces, escapes, arrays or fractions, as CBOR in
 * content. A map's pairs are written to a level of their own, and go after
 * its head, which has their number, when it ends. */
static void cbor(const char *text)
{
    static uint8_t inner[5][8192];
    recon_writer_t w[6];
    size_t items[6] = { 0 };   /* keys and values */
    size_t depth = 0;

    recon_w_init(&w[0], content, sizeof(content));
    for (const char *s = text; *s != '\0';) {
        if (*s == '{') {
            if (depth >= 5U) {
                TEST_FAIL_MESSAGE(text);
                return;
            }
            recon_w_init(&w[depth + 1U], inner[depth], sizeof(inner[0]));
            depth++;
            items[depth] = 0;
            s++;
        } else if (*s == '}') {
            const recon_writer_t *const in = &w[depth];
            recon_writer_t *out;

            TEST_ASSERT_TRUE(depth > 0U && items[depth] % 2U == 0U);
            out = &w[depth - 1U];
            recon_w_head(out, 5, items[depth] / 2U);
            TEST_ASSERT_TRUE(in->ok && out->len + in->len <= out->cap);
            memcpy(out->buf + out->len, in->buf, in->len);
            out->len += in->len;
            depth--;
            items[depth]++;
            s++;
        } else if (*s == ',' || *s == ':') {
            s++;
        } else {
            s = scalar(s, &w[depth]);
            items[depth]++;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(depth == 0U && items[0] == 1U, text);
    TEST_ASSERT_TRUE_MESSAGE(w[0].ok && recon_cbor_check(content, w[0].len), text);   /* the keys are in order */
    len = w[0].len;
}

static bool list(const char *text)
{
    cbor(text);
    return ref_site_list_ok(content, len, "GW-0001");
}

static bool readings(const char *text)
{
    cbor(text);
    return ref_site_readings_ok(content, len);
}

#define GW "\"gateways\":{\"GW-0001\":{}}"

/* --- The list ---------------------------------------------------------------------- */

static void test_a_list_with_this_gateway_is_taken(void)
{
    TEST_ASSERT_TRUE(list("{}"));   /* nobody has configured it */
    TEST_ASSERT_TRUE(list("{\"site\":\"site-12\",\"devices\":{}," GW "}"));   /* nobody may come in */
    TEST_ASSERT_TRUE(list("{\"site\":\"site-12\",\"devices\":{\"SN-0001\":{\"released\":true},\"SN-0042\":{}},"
                          "\"gateways\":{\"GW-0001\":{},\"GW-0002\":{}}}"));
}

static void test_another_sites_list_is_refused(void)
{
    TEST_ASSERT_FALSE(list("{\"site\":\"site-13\",\"devices\":{},\"gateways\":{\"GW-0002\":{}}}"));
    TEST_ASSERT_FALSE(list("{\"site\":\"site-13\",\"devices\":{},\"gateways\":{\"GW-00010\":{}}}"));
    TEST_ASSERT_FALSE(list("{\"site\":\"site-13\",\"devices\":{},\"gateways\":{\"GW-000\":{}}}"));
}

static void test_a_list_with_a_fault_is_refused_whole(void)
{
    static const char *const bad[] = {
        "{\"site\":\"s\"," GW "}",                                        /* no devices */
        "{\"site\":\"s\",\"devices\":{}}",
        "{\"devices\":{}," GW "}",
        "{\"more\":1,\"site\":\"s\",\"devices\":{}," GW "}",              /* unknown */
        "{\"site\":1,\"devices\":{}," GW "}",
        "{\"site\":\"a/b\",\"devices\":{}," GW "}",
        "{\"site\":\"\",\"devices\":{}," GW "}",
        "{\"site\":\"s\",\"devices\":1," GW "}",
        "{\"site\":\"s\",\"devices\":{},\"gateways\":1}",
        "{\"site\":\"s\",\"devices\":{},\"gateways\":{}}",
        "{\"site\":\"s\",\"devices\":{},\"gateways\":{\"GW-0001\":{\"released\":true}}}",
        "{\"site\":\"s\",\"devices\":{},\"gateways\":{\"GW-0001\":1}}",
        "{\"site\":\"s\",\"devices\":{\"site\":{}}," GW "}",              /* the site's own topics */
        "{\"site\":\"s\",\"devices\":{\"SN-1\":{},\"GW-0001\":{}}," GW "}",   /* in both */
        "{\"site\":\"s\",\"devices\":{\"+\":{}}," GW "}",
        "{\"site\":\"s\",\"devices\":{\"SN/1\":{}}," GW "}",
        "{\"site\":\"s\",\"devices\":{\"SN 1\":{}}," GW "}",
        "{\"site\":\"s\",\"devices\":{1:{}}," GW "}",
        "{\"site\":\"s\",\"devices\":{\"SN-1\":true}," GW "}",
        "{\"site\":\"s\",\"devices\":{\"SN-1\":{\"released\":false}}," GW "}",
        "{\"site\":\"s\",\"devices\":{\"SN-1\":{\"released\":1}}," GW "}",
        "{\"site\":\"s\",\"devices\":{\"SN-1\":{\"held\":true}}," GW "}",
        "{\"site\":\"s\",\"devices\":{\"SN-1\":{\"held\":true,\"released\":true}}," GW "}",
        "1",
    };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(list(bad[i]), bad[i]);
    }
}

static void test_the_longest_names_and_the_most_gateways(void)
{
    char name[66];

    for (size_t n = 64; n <= 65U; n++) {
        memset(name, 'a', sizeof(name));
        name[n] = '\0';
        (void)snprintf(json, sizeof(json), "{\"site\":\"s\",\"devices\":{\"%s\":{}}," GW "}", name);
        TEST_ASSERT_EQUAL(n == 64U, list(json));
    }
    TEST_ASSERT_TRUE(list("{\"site\":\"s\",\"devices\":{},\"gateways\":{\"1\":{},\"2\":{},\"3\":{},\"4\":{},\"5\":{},"
                          "\"6\":{},\"7\":{},\"GW-0001\":{}}}"));
    TEST_ASSERT_FALSE(list("{\"site\":\"s\",\"devices\":{},\"gateways\":{\"1\":{},\"2\":{},\"3\":{},\"4\":{},\"5\":{},"
                           "\"6\":{},\"7\":{},\"8\":{},\"GW-0001\":{}}}"));
}

/* --- The readings ------------------------------------------------------------------- */

static void test_waits_by_topic_are_taken(void)
{
    TEST_ASSERT_TRUE(readings("{}"));
    TEST_ASSERT_TRUE(readings("{\"topics\":{\"+/event\":{\"wait_ms\":250},"
                              "\"+/telemetry\":{\"live_ms\":0,\"wait_ms\":3600000},"
                              "\"GW-0001/plant/#\":{\"wait_ms\":60000}},\"live_until\":1798632000}"));
    TEST_ASSERT_TRUE(readings("{\"topics\":{\"SN-1/a/+/x\":{\"wait_ms\":1},\"SN-1/a/b/y\":{\"wait_ms\":1}}}"));
}

static void test_readings_with_a_fault_are_refused_whole(void)
{
    static const char *const bad[] = {
        "{\"topics\":{}}",
        "{\"live_until\":1}",
        "{\"topics\":1}",
        "{\"more\":1,\"topics\":{\"+/a\":{\"wait_ms\":1}}}",
        "{\"topics\":{\"+/a\":{\"wait_ms\":1}},\"live_until\":true}",
        "{\"topics\":{\"+/a\":{\"wait_ms\":1}},\"live_until\":9007199254740992}",
        "{\"topics\":{\"+/a\":{}}}",
        "{\"topics\":{\"+/a\":1}}",
        "{\"topics\":{\"+/a\":{\"live_ms\":1}}}",
        "{\"topics\":{\"+/a\":{\"wait_ms\":3600001}}}",
        "{\"topics\":{\"+/a\":{\"wait_ms\":\"1\"}}}",
        "{\"topics\":{\"+/a\":{\"live_ms\":3600001,\"wait_ms\":1}}}",
        "{\"topics\":{\"+/a\":{\"live_ms\":true,\"wait_ms\":1}}}",
        "{\"topics\":{\"+/a\":{\"more\":1,\"wait_ms\":1}}}",
        "{\"topics\":{1:{\"wait_ms\":1}}}",
    };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(readings(bad[i]), bad[i]);
    }
}

static bool one_filter(const char *f)
{
    (void)snprintf(json, sizeof(json), "{\"topics\":{\"%s\":{\"wait_ms\":1}}}", f);
    return readings(json);
}

static void test_filters_that_are_none_are_refused(void)
{
    static const char *const bad[] = { "",    "+",    "SN-1", "#",     "#/a",  "+/",    "/a",   "+//a",
                                       "+/a/", "+/#/a", "+/a/#/b", "+/a#", "+/a+", "S N/a", "+a/b", "+/a\x1f" };
    char longest[258];

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(one_filter(bad[i]), bad[i]);
    }
    memset(longest, 'a', sizeof(longest));
    memcpy(longest, "+/", 2);
    longest[256] = '\0';
    TEST_ASSERT_TRUE(one_filter(longest));
    longest[256] = 'a';
    longest[257] = '\0';
    TEST_ASSERT_FALSE(one_filter(longest));
}

/* The store would store its own batches, without end; or a registration,
 * which is worth nothing late. */
static void test_what_a_store_may_never_take_is_refused(void)
{
    static const char *const bad[] = { "+/#", "site/#", "+/+", "site/batch", "+/batch", "site/+", "+/state",
                                       "+/register", "SN-0001/register", "SN-0001/+/x", "+/cfg/state", "+/cfg/#", "+/cfg",
                                       "SN-0001/#", "+/health" };
    static const char *const good[] = { "+/telemetry", "site/other", "+/batch/x", "SN-0001/batch", "SN-0001/state",
                                        "+/health/x", "+/telemetry/#" };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(one_filter(bad[i]), bad[i]);
    }
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        TEST_ASSERT_TRUE_MESSAGE(one_filter(good[i]), good[i]);
    }
}

static void test_two_filters_that_meet_are_refused(void)
{
    static const struct {
        const char *a, *b;   /* the shorter first */
        bool meet;
    } pairs[] = {
        { "+/a", "S/a", true },         { "+/a", "S/b", false },       { "+/a", "+/a/#", true },
        { "+/a", "+/a/b", false },      { "+/a/#", "S/a/b/c", true },  { "+/a/+", "+/b/c", false },
        { "S/b/+", "+/b/+/d", false },  { "S/b/+/c", "S/b/bb/c", true },   { "T/a/#", "S/a/b/c", false },
        { "+/a/b", "+/a/bb", false },
    };

    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        const char *first = pairs[i].a, *second = pairs[i].b;

        if (strlen(first) == strlen(second) && strcmp(first, second) > 0) {
            first = pairs[i].b;
            second = pairs[i].a;
        }
        (void)snprintf(json, sizeof(json), "{\"topics\":{\"%s\":{\"wait_ms\":1},\"%s\":{\"wait_ms\":1}}}", first, second);
        TEST_ASSERT_EQUAL_MESSAGE(!pairs[i].meet, readings(json), json);
    }
}

static void test_at_most_64_topics(void)
{
    for (int most = 64; most <= 65; most++) {
        size_t n = (size_t)snprintf(json, sizeof(json), "{\"topics\":{");

        for (int i = 0; i < most; i++) {
            n += (size_t)snprintf(&json[n], sizeof(json) - n, "%s\"+/t%02d\":{\"wait_ms\":1}", i == 0 ? "" : ",", i);
        }
        (void)snprintf(&json[n], sizeof(json) - n, "}}");
        TEST_ASSERT_EQUAL(most == 64, readings(json));
    }
}

/* --- The files -------------------------------------------------------------------------- */

static void test_a_file_has_the_content_and_an_empty_one_keeps_it(void)
{
    char dir[] = "/tmp/site-XXXXXX";
    char path[64];
    uint8_t got[64];
    struct stat st;
    FILE *f;

    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    (void)snprintf(path, sizeof(path), "%s/site.cbor", dir);
    cbor("{}");
    TEST_ASSERT_EQUAL_INT(REF_SITE_KEPT, ref_site_write(dir, "site", content, len));
    TEST_ASSERT_EQUAL_INT(-1, stat(path, &st));   /* there was none */

    cbor("{\"site\":\"s\",\"devices\":{}," GW "}");
    TEST_ASSERT_EQUAL_INT(REF_SITE_WRITTEN, ref_site_write(dir, "site", content, len));
    TEST_ASSERT_EQUAL_INT(REF_SITE_KEPT, ref_site_write(dir, "site", (const uint8_t *)"\xa0", 1));
    f = fopen(path, "rb");
    if (f == NULL) {
        TEST_FAIL_MESSAGE("no file");
        return;
    }
    TEST_ASSERT_EQUAL_UINT(len, fread(got, 1, sizeof(got), f));
    TEST_ASSERT_EQUAL_MEMORY(content, got, len);
    (void)fclose(f);

    TEST_ASSERT_EQUAL_INT(0, unlink(path));
    TEST_ASSERT_EQUAL_INT(0, rmdir(dir));   /* nothing else was left there */
    TEST_ASSERT_EQUAL_INT(REF_SITE_FAILED, ref_site_write(dir, "site", content, len));
    TEST_ASSERT_EQUAL_INT(ENOENT, errno);
}

static void test_a_folder_whose_files_paths_are_too_long(void)
{
    char dir[130];

    memset(dir, 'd', sizeof(dir));
    dir[127U - strlen("/readings.cbor")] = '\0';
    TEST_ASSERT_TRUE(ref_site_dir_ok(dir));
    dir[strlen(dir)] = 'd';
    dir[128U - strlen("/readings.cbor")] = '\0';
    TEST_ASSERT_FALSE(ref_site_dir_ok(dir));
    TEST_ASSERT_FALSE(ref_site_dir_ok(""));
    cbor("{\"site\":\"s\",\"devices\":{}," GW "}");
    TEST_ASSERT_EQUAL_INT(REF_SITE_FAILED, ref_site_write(dir, "readings", content, len));
    TEST_ASSERT_EQUAL_INT(ENAMETOOLONG, errno);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_list_with_this_gateway_is_taken);
    RUN_TEST(test_another_sites_list_is_refused);
    RUN_TEST(test_a_list_with_a_fault_is_refused_whole);
    RUN_TEST(test_the_longest_names_and_the_most_gateways);
    RUN_TEST(test_waits_by_topic_are_taken);
    RUN_TEST(test_readings_with_a_fault_are_refused_whole);
    RUN_TEST(test_filters_that_are_none_are_refused);
    RUN_TEST(test_what_a_store_may_never_take_is_refused);
    RUN_TEST(test_two_filters_that_meet_are_refused);
    RUN_TEST(test_at_most_64_topics);
    RUN_TEST(test_a_file_has_the_content_and_an_empty_one_keeps_it);
    RUN_TEST(test_a_folder_whose_files_paths_are_too_long);
    return UNITY_END();
}
