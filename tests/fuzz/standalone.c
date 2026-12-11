/*
 * A fuzz target without libFuzzer: runs each file in the directories or
 * files named, once. So the seeds and any input that once failed stay
 * unit tests in every build (tests/fuzz/CMakeLists.txt).
 */
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static int run_file(const char *path)
{
    static uint8_t buf[1 << 20];
    FILE *f = fopen(path, "rb");
    size_t n;

    if (f == NULL) {
        fprintf(stderr, "%s: can't open\n", path);
        return 1;
    }
    n = fread(buf, 1, sizeof(buf), f);
    (void)fclose(f);
    (void)LLVMFuzzerTestOneInput(buf, n);
    return 0;
}

/* It walks the corpus folders; a host tool, not the client (EVT-9). */
static int run(const char *path, unsigned int *count)   /* NOLINT(misc-no-recursion) */
{
    struct stat st;
    DIR *d;
    const struct dirent *e;
    char child[4096];
    int failed = 0;

    if (stat(path, &st) != 0) {
        fprintf(stderr, "%s: not found\n", path);
        return 1;
    }
    if (!S_ISDIR(st.st_mode)) {
        (*count)++;
        return run_file(path);
    }
    d = opendir(path);
    if (d == NULL) {
        return 1;
    }
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') {
            continue;
        }
        if ((size_t)snprintf(child, sizeof(child), "%s/%s", path, e->d_name) >= sizeof(child)) {
            failed = 1;
            continue;
        }
        failed |= run(child, count);
    }
    (void)closedir(d);
    return failed;
}

int main(int argc, char **argv)
{
    unsigned int count = 0;
    int failed = 0;

    for (int i = 1; i < argc; i++) {
        failed |= run(argv[i], &count);
    }
    printf("%u inputs\n", count);
    return failed != 0 || count == 0U ? EXIT_FAILURE : EXIT_SUCCESS;
}
