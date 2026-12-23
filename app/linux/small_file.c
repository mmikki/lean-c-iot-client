/* Small text files: small_file.h. */
#include "small_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool small_file_read(const char *path, char *text, size_t cap)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    struct stat st;
    size_t len = 0;
    ssize_t n = -1;

    text[0] = '\0';
    if (fd < 0) {
        return false;
    }
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
        while (len < cap && ((n = read(fd, &text[len], cap - len)) > 0 || (n < 0 && errno == EINTR))) {
            len += n > 0 ? (size_t)n : 0U;
        }
    }
    (void)close(fd);
    if (n != 0 || len >= cap) {
        text[0] = '\0';
        errno = EINVAL;
        return false;
    }
    text[len] = '\0';
    return true;
}

bool small_file_write_all(int fd, const char *b, size_t n)
{
    while (n > 0U) {
        ssize_t w = write(fd, b, n);

        if (w < 0 && errno == EINTR) {
            continue;
        }
        if (w <= 0) {
            return false;
        }
        b += w;
        n -= (size_t)w;
    }
    return true;
}

bool small_file_replace(const char *path, const char *text, size_t len, unsigned int mode)
{
    char tmp[SMALL_PATH_MAX + 4U];
    bool ok;
    int fd;

    if (strlen(path) >= SMALL_PATH_MAX || strchr(path, '/') == NULL) {
        errno = EINVAL;
        return false;
    }
    (void)snprintf(tmp, sizeof(tmp), "%s.new", path);
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, (mode_t)mode);
    ok = fd >= 0 && small_file_write_all(fd, text, len) && fsync(fd) == 0;
    if (fd >= 0) {
        ok = close(fd) == 0 && ok;
    }
    if (!ok || rename(tmp, path) != 0) {
        return false;
    }
    *strrchr(tmp, '/') = '\0';
    fd = open(tmp, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) {
        (void)fsync(fd);
        (void)close(fd);
    }
    return true;
}
