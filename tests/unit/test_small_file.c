/*
 * The small files of iotc-ref's root programs (app/linux/small_file.h): read
 * whole or not at all, whoever made them, and replaced in one step.
 */
#include "small_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "unity.h"

static char dir[32], path[64], other[64];
static char text[16];

void setUp(void)
{
    strcpy(dir, "/tmp/small-XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    (void)snprintf(path, sizeof(path), "%s/record", dir);
    (void)snprintf(other, sizeof(other), "%s/record.new", dir);
    memset(text, 'x', sizeof(text));
}

void tearDown(void)
{
    (void)unlink(path);
    (void)unlink(other);
    (void)rmdir(path);
    TEST_ASSERT_EQUAL_INT(0, rmdir(dir));   /* nothing else was left there */
}

static void refused(int why)
{
    errno = 0;
    TEST_ASSERT_FALSE(small_file_read(path, text, sizeof(text)));
    TEST_ASSERT_EQUAL_INT(why, errno);
    TEST_ASSERT_EQUAL_STRING("", text);
}

static void test_a_file_is_read_whole_up_to_the_buffer(void)
{
    TEST_ASSERT_TRUE(small_file_replace(path, "", 0, 0600));
    TEST_ASSERT_TRUE(small_file_read(path, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING("", text);
    TEST_ASSERT_TRUE(small_file_replace(path, "123456789012345", 15, 0600));
    TEST_ASSERT_TRUE(small_file_read(path, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING("123456789012345", text);
}

static void test_a_file_a_byte_too_long_is_not_read_in_part(void)
{
    TEST_ASSERT_TRUE(small_file_replace(path, "1234567890123456", 16, 0600));
    refused(EINVAL);
}

static void test_no_file_is_told_apart(void)
{
    refused(ENOENT);
}

static void test_what_is_not_a_file_is_refused_without_waiting(void)
{
    TEST_ASSERT_EQUAL_INT(0, mkfifo(path, 0600));   /* no one writes: a plain open() would wait for good */
    refused(EINVAL);
    TEST_ASSERT_EQUAL_INT(0, unlink(path));
    TEST_ASSERT_EQUAL_INT(0, mkdir(path, 0700));
    refused(EINVAL);
    TEST_ASSERT_EQUAL_INT(0, rmdir(path));
    TEST_ASSERT_EQUAL_INT(0, symlink("/etc/hostname", path));
    refused(ELOOP);
}

static void test_a_file_is_replaced_with_its_mode_and_nothing_left(void)
{
    struct stat st;

    TEST_ASSERT_TRUE(small_file_replace(path, "a longer one", 12, 0600));
    TEST_ASSERT_TRUE(small_file_replace(path, "new", 3, 0600));
    TEST_ASSERT_TRUE(small_file_read(path, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING("new", text);
    TEST_ASSERT_EQUAL_INT(0, stat(path, &st));
    TEST_ASSERT_EQUAL_INT(0600, st.st_mode & 0777U);
    TEST_ASSERT_EQUAL_INT(-1, access(other, F_OK));
}

static void test_a_link_in_the_new_files_place_is_not_followed(void)
{
    char victim[64];

    (void)snprintf(victim, sizeof(victim), "%s/victim", dir);
    TEST_ASSERT_TRUE(small_file_replace(path, "old", 3, 0600));
    TEST_ASSERT_EQUAL_INT(0, symlink(victim, other));
    TEST_ASSERT_FALSE(small_file_replace(path, "new", 3, 0600));
    TEST_ASSERT_EQUAL_INT(-1, access(victim, F_OK));
    TEST_ASSERT_TRUE(small_file_read(path, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING("old", text);
}

static void test_a_path_it_can_not_replace_is_refused(void)
{
    char longest[SMALL_PATH_MAX + 1U];

    memset(longest, 'a', sizeof(longest));
    longest[0] = '/';
    longest[SMALL_PATH_MAX] = '\0';
    errno = 0;
    TEST_ASSERT_FALSE(small_file_replace(longest, "", 0, 0600));
    TEST_ASSERT_EQUAL_INT(EINVAL, errno);
    errno = 0;
    TEST_ASSERT_FALSE(small_file_replace("record", "", 0, 0600));
    TEST_ASSERT_EQUAL_INT(EINVAL, errno);
    TEST_ASSERT_EQUAL_INT(0, mkdir(path, 0700));
    TEST_ASSERT_FALSE(small_file_replace(path, "", 0, 0600));   /* a folder there: rename() refuses */
}

static void test_a_write_that_fails_says_so(void)
{
    static const char block[4096];
    int ends[2], i;

    TEST_ASSERT_FALSE(small_file_write_all(-1, "x", 1));
    TEST_ASSERT_EQUAL_INT(0, pipe(ends));
    TEST_ASSERT_EQUAL_INT(0, fcntl(ends[1], F_SETFL, O_NONBLOCK));
    for (i = 0; i < 1024 && small_file_write_all(ends[1], block, sizeof(block)); i++) {
    }
    TEST_ASSERT_LESS_THAN_INT(1024, i);   /* full: it gave up, and didn't wait */
    (void)close(ends[0]);
    (void)close(ends[1]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_file_is_read_whole_up_to_the_buffer);
    RUN_TEST(test_a_file_a_byte_too_long_is_not_read_in_part);
    RUN_TEST(test_no_file_is_told_apart);
    RUN_TEST(test_what_is_not_a_file_is_refused_without_waiting);
    RUN_TEST(test_a_file_is_replaced_with_its_mode_and_nothing_left);
    RUN_TEST(test_a_link_in_the_new_files_place_is_not_followed);
    RUN_TEST(test_a_path_it_can_not_replace_is_refused);
    RUN_TEST(test_a_write_that_fails_says_so);
    return UNITY_END();
}
