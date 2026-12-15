/*
 * The PAL's store on a flash, through LittleFS (iotc_store_lfs.h;
 * api-design.md, section 24).
 */
#include <string.h>

#include "iotc_store_lfs.h"

#define TEMP_SUFFIX ".t"   /* a write on its way: no record's name has a '.' */

/* --- LittleFS's block device: the flash ------------------------------------------- */

static int bd_read(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, void *buf, lfs_size_t size)
{
    const iotc_flash_t *f = ((const iotc_store_lfs_t *)c->context)->flash;

    return f->read(f, block, off, buf, size);
}

static int bd_prog(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, const void *buf, lfs_size_t size)
{
    const iotc_flash_t *f = ((const iotc_store_lfs_t *)c->context)->flash;

    return f->prog(f, block, off, buf, size);
}

static int bd_erase(const struct lfs_config *c, lfs_block_t block)
{
    const iotc_flash_t *f = ((const iotc_store_lfs_t *)c->context)->flash;

    return f->erase(f, block);
}

static int bd_sync(const struct lfs_config *c)
{
    (void)c;
    return 0;   /* a program is done when it returns */
}

/* --- Names ------------------------------------------------------------------------------ */

/* "/<name>", and with temp "/<name>.t". false for a name the contract
 * doesn't allow: it would be a path. */
static bool path_of(const char *name, bool temp, char *path, size_t cap)
{
    size_t len = strlen(name);

    if (len == 0U || len > IOTC_STORE_NAME_MAX || strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_-") != len ||
        len + sizeof("/" TEMP_SUFFIX) > cap) {
        return false;
    }
    path[0] = '/';
    memcpy(&path[1], name, len);
    path[len + 1U] = '\0';
    if (temp) {
        memcpy(&path[len + 1U], TEMP_SUFFIX, sizeof(TEMP_SUFFIX));
    }
    return true;
}

static iotc_status_t status_of(int err)
{
    switch (err) {
    case LFS_ERR_OK: return IOTC_OK;
    case LFS_ERR_NOENT: return IOTC_E_NOT_FOUND;
    case LFS_ERR_NOSPC: return IOTC_E_FULL;
    default: return IOTC_E_INTERNAL;
    }
}

/* What a power loss left of a write: the temporary files. */
static int remove_temps(iotc_store_lfs_t *s)
{
    lfs_dir_t dir;
    struct lfs_info info;
    char path[IOTC_STORE_NAME_MAX + sizeof("/" TEMP_SUFFIX)];
    int err = lfs_dir_open(&s->lfs, &dir, "/");
    bool again = err == 0;

    /* Removing changes the directory: read it again after each. */
    while (again) {
        again = false;
        while ((err = lfs_dir_read(&s->lfs, &dir, &info)) > 0) {
            size_t len = strlen(info.name);

            if (info.type == LFS_TYPE_REG && len > 2U && len < sizeof(path) - 1U &&
                strcmp(&info.name[len - 2U], TEMP_SUFFIX) == 0) {
                path[0] = '/';
                memcpy(&path[1], info.name, len + 1U);
                (void)lfs_dir_close(&s->lfs, &dir);
                err = lfs_remove(&s->lfs, path);
                if (err == 0) {
                    err = lfs_dir_open(&s->lfs, &dir, "/");
                }
                if (err != 0) {
                    return err;
                }
                again = true;
                break;
            }
        }
    }
    if (err >= 0) {
        err = lfs_dir_close(&s->lfs, &dir);
    }
    return err < 0 ? err : 0;
}

/* After an error in a commit: LittleFS 2.11.3 can leave its program cache
 * holding the failed commit's row, and the next program would trip on it
 * (api-design.md, section 24.6). A mount builds the caches again from the
 * flash, which copy-on-write kept whole; then the write's temporary file
 * goes. Should that fail too, a mount without it: the next mount removes
 * it. */
static void remount(iotc_store_lfs_t *s)
{
    (void)lfs_unmount(&s->lfs);
    if (lfs_mount(&s->lfs, &s->cfg) != 0) {
        s->mounted = false;
        return;
    }
    if (lfs_fs_mkconsistent(&s->lfs) != 0 || remove_temps(s) != 0) {
        (void)lfs_unmount(&s->lfs);
        s->mounted = lfs_mount(&s->lfs, &s->cfg) == 0;
    }
}

/* --- The store --------------------------------------------------------------------------- */

iotc_status_t iotc_store_lfs_mount(iotc_store_lfs_t *s, const iotc_flash_t *flash, bool *formatted)
{
    struct lfs_config *c = &s->cfg;
    int err;

    memset(s, 0, sizeof(*s));
    *formatted = false;
    s->flash = flash;
    c->context = s;
    c->read = bd_read;
    c->prog = bd_prog;
    c->erase = bd_erase;
    c->sync = bd_sync;
    c->read_size = flash->row_size;
    c->prog_size = flash->row_size;
    c->block_size = flash->page_size;
    c->block_count = flash->pages;
    c->block_cycles = 500;   /* wear: move a metadata pair after this many erases */
    c->cache_size = IOTC_STORE_CACHE;
    c->lookahead_size = IOTC_STORE_LOOKAHEAD;
    c->read_buffer = s->read_buf;
    c->prog_buffer = s->prog_buf;
    c->lookahead_buffer = s->lookahead;
    c->name_max = IOTC_STORE_NAME_MAX + sizeof(TEMP_SUFFIX) - 1U;

    err = lfs_mount(&s->lfs, c);
    if (err == LFS_ERR_CORRUPT) {
        /* No file system: a new flash. A new one, empty. Any other error
         * leaves the flash as it is, and the store without records. */
        err = lfs_format(&s->lfs, c);
        if (err == 0) {
            err = lfs_mount(&s->lfs, c);
        }
        if (err != 0) {
            s->error = err;
            return IOTC_E_INTERNAL;
        }
        *formatted = true;
    } else if (err != 0) {
        s->error = err;
        return IOTC_E_INTERNAL;
    }
    err = lfs_fs_mkconsistent(&s->lfs);
    if (err == 0) {
        err = remove_temps(s);
    }
    if (err != 0) {
        s->error = err;
        (void)lfs_unmount(&s->lfs);
        return IOTC_E_INTERNAL;
    }
    s->mounted = true;
    return IOTC_OK;
}

void iotc_store_lfs_unmount(iotc_store_lfs_t *s)
{
    if (s->mounted) {
        (void)lfs_unmount(&s->lfs);
        s->mounted = false;
    }
}

static int open_file(iotc_store_lfs_t *s, const char *path, int flags)
{
    memset(&s->file_cfg, 0, sizeof(s->file_cfg));
    s->file_cfg.buffer = s->file_buf;
    return lfs_file_opencfg(&s->lfs, &s->file, path, flags, &s->file_cfg);
}

iotc_status_t iotc_store_lfs_read(iotc_store_lfs_t *s, const char *name, uint8_t *buf, size_t cap, size_t *len)
{
    size_t got = 0;
    iotc_status_t status;
    char path[IOTC_STORE_NAME_MAX + sizeof("/" TEMP_SUFFIX)];
    lfs_soff_t size;

    *len = 0;
    if (!s->mounted || !path_of(name, false, path, sizeof(path))) {
        return IOTC_E_NOT_FOUND;
    }
    if (open_file(s, path, LFS_O_RDONLY) != 0) {
        return IOTC_E_NOT_FOUND;
    }
    size = lfs_file_size(&s->lfs, &s->file);
    (void)lfs_file_close(&s->lfs, &s->file);
    if (size < 0) {
        return IOTC_E_INTERNAL;
    }
    if ((size_t)size > cap) {
        return IOTC_E_TOO_LARGE;
    }
    status = iotc_store_lfs_read_at(s, name, 0, buf, (size_t)size, &got);
    if (status == IOTC_OK && got != (size_t)size) {
        status = IOTC_E_INTERNAL;
    }
    *len = status == IOTC_OK ? got : 0U;
    return status;
}

iotc_status_t iotc_store_lfs_read_at(iotc_store_lfs_t *s, const char *name, size_t offset, uint8_t *buf,
                                     size_t len, size_t *got)
{
    char path[IOTC_STORE_NAME_MAX + sizeof("/" TEMP_SUFFIX)];
    lfs_soff_t at;
    lfs_ssize_t n = 0;

    *got = 0;
    if (!s->mounted || !path_of(name, false, path, sizeof(path))) {
        return IOTC_E_NOT_FOUND;
    }
    if (open_file(s, path, LFS_O_RDONLY) != 0) {
        return IOTC_E_NOT_FOUND;
    }
    at = offset <= (size_t)LFS_FILE_MAX ? lfs_file_seek(&s->lfs, &s->file, (lfs_soff_t)offset, LFS_SEEK_SET) : -1;
    if (at >= 0 && len > 0U) {
        n = lfs_file_read(&s->lfs, &s->file, buf, (lfs_size_t)len);   /* fewer at its end, none past it */
    }
    (void)lfs_file_close(&s->lfs, &s->file);
    if (at < 0 || n < 0) {
        return IOTC_E_INTERNAL;
    }
    *got = (size_t)n;
    return IOTC_OK;
}

iotc_status_t iotc_store_lfs_write(iotc_store_lfs_t *s, const char *name, const iotc_blob_t *parts, size_t n)
{
    char path[IOTC_STORE_NAME_MAX + sizeof("/" TEMP_SUFFIX)];
    char temp[IOTC_STORE_NAME_MAX + sizeof("/" TEMP_SUFFIX)];
    int err;

    if (!path_of(name, false, path, sizeof(path)) || !path_of(name, true, temp, sizeof(temp))) {
        return IOTC_E_ARG;
    }
    if (!s->mounted) {
        return IOTC_E_NOT_FOUND;
    }
    /* The new record in a file of its own: the old one stays as it is until
     * the rename replaces it, in one commit. */
    err = open_file(s, temp, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
    if (err != 0) {
        return status_of(err);
    }
    for (size_t i = 0; i < n && err == 0; i++) {
        lfs_ssize_t w = parts[i].len > 0U ? lfs_file_write(&s->lfs, &s->file, parts[i].data, (lfs_size_t)parts[i].len)
                                          : 0;

        err = w < 0 ? (int)w : (size_t)w == parts[i].len ? 0 : LFS_ERR_NOSPC;
    }
    {
        int closed = lfs_file_close(&s->lfs, &s->file);

        err = err != 0 ? err : closed;
    }
    if (err == 0) {
        err = lfs_rename(&s->lfs, temp, path);
    }
    if (err != 0) {
        remount(s);   /* the old record stays; the temporary file goes */
    }
    return status_of(err);
}

void iotc_store_lfs_erase(iotc_store_lfs_t *s, const char *name)
{
    char path[IOTC_STORE_NAME_MAX + sizeof("/" TEMP_SUFFIX)];

    if (s->mounted && path_of(name, false, path, sizeof(path))) {
        int err = lfs_remove(&s->lfs, path);

        if (err != 0 && err != LFS_ERR_NOENT) {
            remount(s);
        }
    }
}

long iotc_store_lfs_used(iotc_store_lfs_t *s)
{
    return s->mounted ? (long)lfs_fs_size(&s->lfs) : -1L;
}
