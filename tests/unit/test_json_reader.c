/* The JSON reader (REG-12): values by path, in place, and every malformed
 * or mistyped input refused. */
#include <string.h>

#include "iotc/iotc_json.h"
#include "unity.h"

static iotc_json_t j;

void setUp(void) {}
void tearDown(void) {}

static iotc_status_t parse(const char *text)
{
    return iotc_json_parse(&j, text, strlen(text));
}

static void test_only_a_valid_object_parses(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse(" \n{\"a\":1}"));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, parse("[1,2]"));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, parse("\"text\""));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, parse("{\"a\":1"));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, parse("{\"a\":01}"));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, parse("{\"a\":\"\xff\"}"));   /* not UTF-8 */
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, parse("   "));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_json_parse(&j, NULL, 0));
}

static void test_values_are_found_by_dotted_path_in_place(void)
{
    static const char text[] = "{\"v\":1,\"settings\":{\"level\":{\"reg\":\"debug\"},\"on\":true}}";
    const char *s;
    size_t n;
    uint32_t u;
    bool b;
    iotc_json_t settings;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse(text));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_str(&j, "settings.level.reg", &s, &n));
    TEST_ASSERT_EQUAL_size_t(5, n);
    TEST_ASSERT_EQUAL_MEMORY("debug", s, 5);
    TEST_ASSERT_TRUE(s > text && s < text + sizeof(text));   /* not a copy */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_u32(&j, "v", &u));
    TEST_ASSERT_EQUAL_UINT32(1, u);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_bool(&j, "settings.on", &b));
    TEST_ASSERT_TRUE(b);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_obj(&j, "settings", &settings));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_str(&settings, "level.reg", &s, &n));
}

static void test_missing_and_mistyped_values_are_told_apart(void)
{
    const char *s;
    size_t n;
    uint32_t u;
    bool b;
    iotc_json_t o;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse("{\"n\":5,\"s\":\"x\",\"o\":{},\"z\":null}"));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, iotc_json_get_str(&j, "absent", &s, &n));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, iotc_json_get_u32(&j, "o.n", &u));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_json_get_str(&j, "n", &s, &n));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_json_get_u32(&j, "s", &u));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_json_get_bool(&j, "z", &b));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_json_get_obj(&j, "s", &o));
}

static void test_u32_takes_whole_numbers_in_range_only(void)
{
    uint32_t u = 7;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse("{\"max\":4294967295,\"over\":4294967296,\"neg\":-1,"
                                         "\"frac\":1.5,\"exp\":1e3,\"zero\":0}"));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_u32(&j, "max", &u));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, u);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_u32(&j, "zero", &u));
    TEST_ASSERT_EQUAL_UINT32(0, u);
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_json_get_u32(&j, "over", &u));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_json_get_u32(&j, "neg", &u));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_json_get_u32(&j, "frac", &u));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_json_get_u32(&j, "exp", &u));
}

/* --- iotc_json_each ------------------------------------------------------ */

typedef struct {
    char keys[64];
    size_t len;
    iotc_json_type_t types[8];
    int n;
    int stop_at;
} walk_t;

static iotc_status_t collect(void *ctx, const char *key, size_t key_len,
                             const iotc_json_t *value, iotc_json_type_t type)
{
    walk_t *w = ctx;
    (void)value;
    if (w->n == w->stop_at) {
        return IOTC_E_ARG;
    }
    TEST_ASSERT_TRUE(w->len + key_len + 2U <= sizeof(w->keys));
    memcpy(w->keys + w->len, key, key_len);
    w->len += key_len;
    w->keys[w->len++] = ',';
    w->keys[w->len] = '\0';
    w->types[w->n++] = type;
    return IOTC_OK;
}

static void test_each_walks_every_member_in_order_with_its_type(void)
{
    walk_t walk = { "", 0, { IOTC_JSON_NULL }, 0, -1 };
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse("{\"s\":\"x\",\"n\":1,\"t\":true,\"f\":false,\"z\":null,\"o\":{},\"a\":[]}"));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_each(&j, collect, &walk));
    TEST_ASSERT_EQUAL_STRING("s,n,t,f,z,o,a,", walk.keys);
    TEST_ASSERT_EQUAL_INT(IOTC_JSON_STRING, walk.types[0]);
    TEST_ASSERT_EQUAL_INT(IOTC_JSON_NUMBER, walk.types[1]);
    TEST_ASSERT_EQUAL_INT(IOTC_JSON_TRUE, walk.types[2]);
    TEST_ASSERT_EQUAL_INT(IOTC_JSON_FALSE, walk.types[3]);
    TEST_ASSERT_EQUAL_INT(IOTC_JSON_NULL, walk.types[4]);
    TEST_ASSERT_EQUAL_INT(IOTC_JSON_OBJECT, walk.types[5]);
    TEST_ASSERT_EQUAL_INT(IOTC_JSON_ARRAY, walk.types[6]);
}

static void test_each_stops_at_the_first_refusal(void)
{
    walk_t walk = { "", 0, { IOTC_JSON_NULL }, 0, 1 };
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse("{\"a\":1,\"b\":2,\"c\":3}"));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_json_each(&j, collect, &walk));
    TEST_ASSERT_EQUAL_STRING("a,", walk.keys);

    walk_t none = { "", 0, { IOTC_JSON_NULL }, 0, -1 };
    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse("{}"));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_each(&j, collect, &none));
    TEST_ASSERT_EQUAL_INT(0, none.n);
}

/* Arrays (iotc_json_items()): the forwarder's rules are one. */
typedef struct {
    size_t indexes[8];
    iotc_json_type_t types[8];
    char names[64];
    size_t names_len;
    int n;
    int stop_at;
} items_t;

static iotc_status_t item(void *ctx, size_t index, const iotc_json_t *value, iotc_json_type_t type)
{
    items_t *it = ctx;
    const char *name;
    size_t len;

    if (it->n == it->stop_at) {
        return IOTC_E_ARG;
    }
    it->indexes[it->n] = index;
    it->types[it->n++] = type;
    if (type == IOTC_JSON_OBJECT && iotc_json_get_str(value, "name", &name, &len) == IOTC_OK) {
        TEST_ASSERT_TRUE(it->names_len + len + 2U <= sizeof(it->names));
        memcpy(&it->names[it->names_len], name, len);
        it->names_len += len;
        it->names[it->names_len++] = ',';
        it->names[it->names_len] = '\0';
    }
    return IOTC_OK;
}

static void test_items_walks_an_array_in_order_and_reads_its_objects(void)
{
    items_t it = { { 0 }, { IOTC_JSON_NULL }, "", 0, 0, -1 };
    iotc_json_t arr;

    TEST_ASSERT_EQUAL_INT(IOTC_OK,
                          parse("{\"rules\":[{\"name\":\"a\",\"x\":[1]},2,\"s\",{\"name\":\"b\"},[],null]}"));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_arr(&j, "rules", &arr));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_items(&arr, item, &it));
    TEST_ASSERT_EQUAL_INT(6, it.n);
    TEST_ASSERT_EQUAL_size_t(5, it.indexes[5]);
    TEST_ASSERT_EQUAL_INT(IOTC_JSON_OBJECT, it.types[0]);
    TEST_ASSERT_EQUAL_INT(IOTC_JSON_NUMBER, it.types[1]);
    TEST_ASSERT_EQUAL_INT(IOTC_JSON_STRING, it.types[2]);
    TEST_ASSERT_EQUAL_INT(IOTC_JSON_ARRAY, it.types[4]);
    TEST_ASSERT_EQUAL_INT(IOTC_JSON_NULL, it.types[5]);
    TEST_ASSERT_EQUAL_STRING("a,b,", it.names);   /* the first object's "x" isn't mistaken for an item */
}

static void test_items_refuses_what_isnt_an_array_and_stops_at_a_refusal(void)
{
    items_t it = { { 0 }, { IOTC_JSON_NULL }, "", 0, 0, 1 };
    iotc_json_t arr;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, parse("{\"a\":[1,2,3],\"o\":{\"k\":1},\"e\":[]}"));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_json_get_arr(&j, "o", &arr));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, iotc_json_get_arr(&j, "missing", &arr));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_json_items(&j, item, &it));   /* an object */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_arr(&j, "a", &arr));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_json_items(&arr, item, &it));
    TEST_ASSERT_EQUAL_INT(1, it.n);
    it.n = 0;
    it.stop_at = -1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_arr(&j, "e", &arr));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_items(&arr, item, &it));
    TEST_ASSERT_EQUAL_INT(0, it.n);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_only_a_valid_object_parses);
    RUN_TEST(test_values_are_found_by_dotted_path_in_place);
    RUN_TEST(test_missing_and_mistyped_values_are_told_apart);
    RUN_TEST(test_u32_takes_whole_numbers_in_range_only);
    RUN_TEST(test_each_walks_every_member_in_order_with_its_type);
    RUN_TEST(test_each_stops_at_the_first_refusal);
    RUN_TEST(test_items_walks_an_array_in_order_and_reads_its_objects);
    RUN_TEST(test_items_refuses_what_isnt_an_array_and_stops_at_a_refusal);
    return UNITY_END();
}
