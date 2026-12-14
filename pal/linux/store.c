/*
 * The Linux PAL's storage (CFG-6; api-design.md, section 19.4): each
 * record is the file <state_dir>/<name>.cfg. A record is written to
 * <name>.tmp, flushed, and renamed over the old one, and the directory is
 * flushed, so a power loss leaves the old record or the new one. Without
 * state_dir the PAL has no storage. An optional feature: outside PAL-6's
 * count.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "iotc_pal_linux.h"

/* <state_dir>/<name><ext>, for a name of the contract's characters only. */
static bool path_of(const iotc_pal_t *p, const char *name, const char *ext, char *path, size_t cap)
{
    int n;

    if (p->cfg.state_dir == NULL || name[0] == '\0' || strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_") != strlen(name)) {
        return false;
    }
    n = snprintf(path, cap, "%s/%s%s", p->cfg.state_dir, name, ext);
    return n > 0 && (size_t)n < cap;
}

static bool write_all(int fd, const uint8_t *b, size_t n)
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

/* The signature is the PAL contract's, which other PALs need writable. */
// cppcheck-suppress constParameterPointer
iotc_status_t pal_store_read(iotc_pal_t *p, const char *name, uint8_t *buf, size_t cap, size_t *len)
{
    char path[512];
    struct stat st;
    int fd;
    size_t got = 0;

    *len = 0;
    if (!path_of(p, name, ".cfg", path, sizeof(path))) {
        return IOTC_E_NOT_FOUND;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return IOTC_E_NOT_FOUND;
    }
    if (fstat(fd, &st) != 0 || st.st_size < 0) {
        (void)close(fd);
        return IOTC_E_INTERNAL;
    }
    if ((uint64_t)st.st_size > cap) {
        (void)close(fd);
        return IOTC_E_TOO_LARGE;
    }
    while (got < (size_t)st.st_size) {
        ssize_t r = read(fd, buf + got, (size_t)st.st_size - got);

        if (r < 0 && errno == EINTR) {
            continue;
        }
        if (r <= 0) {
            break;   /* shorter than it was: the module's check finds it */
        }
        got += (size_t)r;
    }
    (void)close(fd);
    *len = got;
    return IOTC_OK;
}

// cppcheck-suppress constParameterPointer
iotc_status_t pal_store_read_at(iotc_pal_t *p, const char *name, size_t offset, uint8_t *buf, size_t len,
                                size_t *got)
{
    char path[512];
    int fd;

    *got = 0;
    if (!path_of(p, name, ".cfg", path, sizeof(path))) {
        return IOTC_E_NOT_FOUND;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return IOTC_E_NOT_FOUND;
    }
    while (*got < len) {
        ssize_t r = pread(fd, buf + *got, len - *got, (off_t)(offset + *got));

        if (r < 0 && errno == EINTR) {
            continue;
        }
        if (r <= 0) {
            break;   /* its end */
        }
        *got += (size_t)r;
    }
    (void)close(fd);
    return IOTC_OK;
}

iotc_status_t pal_store_write(iotc_pal_t *p, const char *name, const iotc_blob_t *parts, size_t n)
{
    char path[512];
    char tmp[512];
    bool ok;
    int fd;

    if (p->cfg.state_dir == NULL) {
        return IOTC_E_NOT_FOUND;
    }
    if (!path_of(p, name, ".cfg", path, sizeof(path)) || !path_of(p, name, ".tmp", tmp, sizeof(tmp))) {
        return IOTC_E_ARG;
    }
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        return IOTC_E_INTERNAL;
    }
    ok = true;
    for (size_t i = 0; ok && i < n; i++) {
        ok = write_all(fd, parts[i].data, parts[i].len);
    }
    ok = ok && fsync(fd) == 0;
    ok = close(fd) == 0 && ok;
    if (!ok || rename(tmp, path) != 0) {
        (void)unlink(tmp);
        return IOTC_E_INTERNAL;
    }
    fd = open(p->cfg.state_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);   /* the rename itself, kept */
    if (fd >= 0) {
        (void)fsync(fd);
        (void)close(fd);
    }
    return IOTC_OK;
}

/* The signature is the PAL contract's, which other PALs need writable. */
// cppcheck-suppress constParameterPointer
void pal_store_erase(iotc_pal_t *p, const char *name)
{
    char path[512];

    if (path_of(p, name, ".cfg", path, sizeof(path))) {
        (void)unlink(path);
    }
}
