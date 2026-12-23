/*
 * iotc-update's decisions (app/linux/update_rules.h): the requests, the
 * record, what a start means, versions, and what RAUC said.
 */
#include <string.h>

#include "unity.h"
#include "update_rules.h"

#define BOOT "6a1c8a52-6f0e-4b8f-9d5e-0c7a4f0f9a11"
#define NEXT_BOOT "0e9d2b11-1c55-4f8a-8a7e-2b1f3c4d5e6f"

static char id[UPD_NAME_MAX + 1U], version[UPD_NAME_MAX + 1U];

void setUp(void)
{
    memset(id, 0, sizeof(id));
    memset(version, 0, sizeof(version));
}

void tearDown(void)
{
}

static upd_ask_t ask(const char *text)
{
    return upd_request(text, strlen(text), id, version);
}

static upd_record_t record(upd_state_t state, char slot)
{
    upd_record_t r;

    memset(&r, 0, sizeof(r));
    r.state = state;
    strcpy(r.id, "u-42");
    strcpy(r.version, "1.3.0");
    r.slot = slot;
    strcpy(r.boot, BOOT);
    return r;
}

static void test_a_version_is_safe_in_an_address_and_as_an_argument(void)
{
    static const char *const good[] = { "1", "1.3.0", "1.3.0-rc1", "v2_b", "01234567890123456789012345678901" };
    static const char *const bad[] = { "", "..", "1..2", "../1", "1/2", "-f", ".1", "1:2", "1 2", "1%2e", "1.3.0\n",
                                       "012345678901234567890123456789012" };

    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        TEST_ASSERT_TRUE_MESSAGE(upd_version_ok(good[i], strlen(good[i])), good[i]);
    }
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(upd_version_ok(bad[i], strlen(bad[i])), bad[i]);
    }
}

static void test_the_three_requests(void)
{
    TEST_ASSERT_EQUAL_INT(UPD_ASK_STATUS, ask("status"));
    TEST_ASSERT_EQUAL_INT(UPD_ASK_WORKS, ask("works"));
    TEST_ASSERT_EQUAL_INT(UPD_ASK_INSTALL, ask("install u-42 1.3.0"));
    TEST_ASSERT_EQUAL_STRING("u-42", id);
    TEST_ASSERT_EQUAL_STRING("1.3.0", version);
}

static void test_nothing_else_is_a_request(void)
{
    static const char *const bad[] = { "", " ", "statu", "status ", "status x", "works\n", "install", "install u-42",
                                       "install u-42 ", "install  u-42 1.3.0", "install u-42 1.3.0 ",
                                       "install u-42 1.3.0 --force", "install u-42 ../1.3.0", "install u-42 https://x/y",
                                       "install u-42;reboot 1.3.0", "install u-42 $(reboot)", "INSTALL u-42 1.3.0" };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(UPD_ASK_BAD, ask(bad[i]), bad[i]);
    }
    TEST_ASSERT_EQUAL_INT(UPD_ASK_BAD, upd_request("status\0x", 8, id, version));
}

static void test_the_record_is_read_as_written(void)
{
    for (int s = UPD_NONE; s <= UPD_FAILED; s++) {
        upd_record_t r = record((upd_state_t)s, 'B'), got;
        char text[UPD_TEXT_MAX];
        size_t len;

        r.old_changed = s % 2 == 0;
        len = upd_record_write(&r, text, sizeof(text));
        TEST_ASSERT_TRUE(upd_record_read(&got, text, len));
        TEST_ASSERT_EQUAL_INT(s, got.state);
        if (s != UPD_NONE) {
            TEST_ASSERT_EQUAL_STRING("u-42", got.id);
            TEST_ASSERT_EQUAL_STRING("1.3.0", got.version);
            TEST_ASSERT_EQUAL_CHAR('B', got.slot);
            TEST_ASSERT_EQUAL_STRING(BOOT, got.boot);
            TEST_ASSERT_EQUAL_INT(s % 2 == 0, got.old_changed);
            for (size_t cut = 1; cut < len - strlen(BOOT); cut++) {
                TEST_ASSERT_FALSE(upd_record_read(&got, text, cut));   /* cut short */
                TEST_ASSERT_EQUAL_INT(UPD_NONE, got.state);
            }
        }
        TEST_ASSERT_EQUAL_UINT(0, upd_record_write(&r, text, 4));
    }
}

static void test_a_damaged_record_is_as_none(void)
{
    static const char *const bad[] = { "", "nonee", "none x", "trial", "trial u-42 1.3.0 C 0 " BOOT,
                                       "trial u-42 1.3.0 B 2 " BOOT, "trial u-42 1.3.0 BB 0 " BOOT,
                                       "trial u 42 1.3.0 B 0 " BOOT, "trial u-42 1/3 B 0 " BOOT,
                                       "trial u-42 1.3.0 B 00 " BOOT, "trial u-42 1.3.0 B 0 " BOOT "x",
                                       "trial u-42 1.3.0 B 0 " BOOT " x", "\xff\xff\xff\xff" };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        upd_record_t r;

        TEST_ASSERT_FALSE_MESSAGE(upd_record_read(&r, bad[i], strlen(bad[i])), bad[i]);
        TEST_ASSERT_EQUAL_INT(UPD_NONE, r.state);
    }
}

static void at_start(upd_state_t before, char to, char runs, const char *boot, upd_state_t after)
{
    upd_record_t r = record(before, to);

    TEST_ASSERT_EQUAL_INT(before != after, upd_at_start(&r, runs, boot));
    TEST_ASSERT_EQUAL_INT(after, r.state);
}

static void test_what_a_start_means(void)
{
    at_start(UPD_INSTALLING, '-', 'A', NEXT_BOOT, UPD_FAILED);     /* the power cut */
    at_start(UPD_INSTALLING, '-', 'A', BOOT, UPD_FAILED);          /* iotc-update itself fell */
    at_start(UPD_RESTART, 'B', 'A', BOOT, UPD_RESTART);            /* the same, after the switch */
    at_start(UPD_RESTART, 'B', 'B', NEXT_BOOT, UPD_TRIAL);
    at_start(UPD_RESTART, 'B', 'A', NEXT_BOOT, UPD_WENT_BACK);
    at_start(UPD_TRIAL, 'B', 'B', BOOT, UPD_TRIAL);
    at_start(UPD_TRIAL, 'B', 'B', NEXT_BOOT, UPD_TRIAL);           /* nothing to go back to: tried again */
    at_start(UPD_TRIAL, 'B', 'A', NEXT_BOOT, UPD_WENT_BACK);
    for (int s = UPD_INSTALLED; s <= UPD_FAILED; s++) {
        at_start((upd_state_t)s, 'B', 'A', NEXT_BOOT, (upd_state_t)s);
    }
    at_start(UPD_NONE, '-', 'A', NEXT_BOOT, UPD_NONE);
}

static void test_versions_compare_by_their_numbers(void)
{
    TEST_ASSERT_EQUAL_INT(0, upd_version_cmp("1.3.0", "1.3.0"));
    TEST_ASSERT_EQUAL_INT(0, upd_version_cmp("1.3", "1.3.0"));
    TEST_ASSERT_EQUAL_INT(0, upd_version_cmp("1.3.0-rc1", "1.3.0"));
    TEST_ASSERT_EQUAL_INT(1, upd_version_cmp("1.10.0", "1.9.3"));
    TEST_ASSERT_EQUAL_INT(-1, upd_version_cmp("1.9.3", "1.10.0"));
    TEST_ASSERT_EQUAL_INT(1, upd_version_cmp("2", "1.99.99"));
    TEST_ASSERT_EQUAL_INT(-1, upd_version_cmp("1.3.1", "1.3.2"));
}

static void test_a_key_is_found_in_its_own_section(void)
{
    static const char ini[] = "top=0\n[a]\nkey=1\nkeys=2\n\n[ab]\nkey=3\nempty=\nbundle.version=1.0.0";
    char v[8];

    TEST_ASSERT_TRUE(upd_ini_get(ini, "a", "key", v, sizeof(v)));
    TEST_ASSERT_EQUAL_STRING("1", v);
    TEST_ASSERT_TRUE(upd_ini_get(ini, "ab", "key", v, sizeof(v)));
    TEST_ASSERT_EQUAL_STRING("3", v);
    TEST_ASSERT_TRUE(upd_ini_get(ini, "ab", "bundle.version", v, sizeof(v)));
    TEST_ASSERT_EQUAL_STRING("1.0.0", v);
    TEST_ASSERT_FALSE(upd_ini_get(ini, "ab", "keys", v, sizeof(v)));
    TEST_ASSERT_FALSE(upd_ini_get(ini, "ab", "empty", v, sizeof(v)));
    TEST_ASSERT_FALSE(upd_ini_get(ini, "b", "key", v, sizeof(v)));
    TEST_ASSERT_FALSE(upd_ini_get(ini, "a", "top", v, sizeof(v)));
    TEST_ASSERT_FALSE(upd_ini_get(ini, "ab", "bundle.version", v, 5));   /* cut short: none */
}

static void test_a_refusal_is_told_from_a_failure(void)
{
    TEST_ASSERT_EQUAL_INT(UPD_REFUSED, upd_why(" 20% Checking bundle failed.\nLastError: signature verification "
                                               "failed: Verify error: certificate has expired\n"));
    TEST_ASSERT_EQUAL_INT(UPD_REFUSED, upd_why("LastError: Compatible mismatch: Expected 'a' but bundle manifest has 'b'"));
    TEST_ASSERT_EQUAL_INT(UPD_REFUSED, upd_why("LastError: Version mismatch: Expected at least '1.0.0' but bundle "
                                               "manifest has '0.9.0'"));
    TEST_ASSERT_EQUAL_INT(UPD_FAILED, upd_why("LastError: Failed to stream bundle https://x/1.raucb: not found"));
    TEST_ASSERT_EQUAL_INT(UPD_FAILED, upd_why("Version mismatch"));   /* not its last word */
    TEST_ASSERT_EQUAL_INT(UPD_FAILED, upd_why(""));
}

static void test_a_damaged_boot_state_is_written_anew(void)
{
    char state[UPD_BOOT_STATE_LEN + 1U];
    char *const order = &state[strlen("# GRUB Environment Block\n")];

    for (int trial = 0; trial < 2; trial++) {
        upd_boot_state_new(state, 'A', trial != 0);
        TEST_ASSERT_TRUE(upd_boot_state_ok(state, UPD_BOOT_STATE_LEN, 'A'));
        TEST_ASSERT_EQUAL_INT(trial != 0, upd_boot_state_ok(state, UPD_BOOT_STATE_LEN, 'B'));
        upd_boot_state_new(state, 'B', trial != 0);
        TEST_ASSERT_TRUE(upd_boot_state_ok(state, UPD_BOOT_STATE_LEN, 'B'));
        TEST_ASSERT_EQUAL_INT(trial != 0, upd_boot_state_ok(state, UPD_BOOT_STATE_LEN, 'A'));
    }
    upd_boot_state_new(state, 'B', false);
    TEST_ASSERT_EQUAL_MEMORY("# GRUB Environment Block\nORDER=B A\nB_OK=1\nB_TRY=0\nA_OK=0\nA_TRY=0\n###", state, 68);
    upd_boot_state_new(state, 'A', true);
    TEST_ASSERT_EQUAL_MEMORY("# GRUB Environment Block\nORDER=A B\nA_OK=1\nA_TRY=1\nB_OK=1\nB_TRY=0\n###", state, 68);

    TEST_ASSERT_FALSE(upd_boot_state_ok(state, 0, 'A'));
    TEST_ASSERT_FALSE(upd_boot_state_ok(state, UPD_BOOT_STATE_LEN - 1U, 'A'));
    state[UPD_BOOT_STATE_LEN] = '#';
    TEST_ASSERT_FALSE(upd_boot_state_ok(state, UPD_BOOT_STATE_LEN + 1U, 'A'));
    state[UPD_BOOT_STATE_LEN - 1U] = '\n';
    TEST_ASSERT_FALSE(upd_boot_state_ok(state, UPD_BOOT_STATE_LEN, 'A'));
    state[UPD_BOOT_STATE_LEN - 1U] = '#';
    state[500] = '\0';
    TEST_ASSERT_FALSE(upd_boot_state_ok(state, UPD_BOOT_STATE_LEN, 'A'));
    state[500] = '#';
    TEST_ASSERT_TRUE(upd_boot_state_ok(state, UPD_BOOT_STATE_LEN, 'A'));
    order[8] = 'C';
    TEST_ASSERT_FALSE(upd_boot_state_ok(state, UPD_BOOT_STATE_LEN, 'A'));
    order[8] = 'B';
    order[0] = 'X';
    TEST_ASSERT_FALSE(upd_boot_state_ok(state, UPD_BOOT_STATE_LEN, 'A'));
    order[0] = 'O';
    state[0] = 'x';
    TEST_ASSERT_FALSE(upd_boot_state_ok(state, UPD_BOOT_STATE_LEN, 'A'));
    memset(state, 0, sizeof(state));
    TEST_ASSERT_FALSE(upd_boot_state_ok(state, UPD_BOOT_STATE_LEN, 'A'));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_version_is_safe_in_an_address_and_as_an_argument);
    RUN_TEST(test_the_three_requests);
    RUN_TEST(test_nothing_else_is_a_request);
    RUN_TEST(test_the_record_is_read_as_written);
    RUN_TEST(test_a_damaged_record_is_as_none);
    RUN_TEST(test_what_a_start_means);
    RUN_TEST(test_versions_compare_by_their_numbers);
    RUN_TEST(test_a_key_is_found_in_its_own_section);
    RUN_TEST(test_a_refusal_is_told_from_a_failure);
    RUN_TEST(test_a_damaged_boot_state_is_written_anew);
    return UNITY_END();
}
