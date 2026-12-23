/* The store's flash in a host file, through semihosting (flash_file.h). */
#include "flash_file.h"

#include <string.h>

#include "board.h"
#include "lfs.h"

/* ARM semihosting's operations. */
#define SYS_OPEN 0x01U
#define SYS_CLOSE 0x02U
#define SYS_WRITE 0x05U
#define SYS_READ 0x06U
#define SYS_SEEK 0x0aU
#define SYS_FLEN 0x0cU
#define MODE_RB_PLUS 3U   /* "r+b": an existing file */
#define MODE_WB_PLUS 7U   /* "w+b": a new one */

static int semihost(uint32_t op, const volatile uint32_t *args)
{
    int result;

    __asm volatile("mov r0, %1\n"
                   "mov r1, %2\n"
                   "bkpt 0xab\n"
                   "mov %0, r0\n"
                   : "=r"(result)
                   : "r"(op), "r"(args)
                   : "r0", "r1", "memory");
    return result;
}

static bool seek(const flash_file_t *f, uint32_t at)
{
    const volatile uint32_t args[2] = { (uint32_t)f->handle, at };

    return semihost(SYS_SEEK, args) == 0;
}

/* Each returns whether all len bytes went. */
static bool file_read(const flash_file_t *f, uint32_t at, void *buf, uint32_t len)
{
    const volatile uint32_t args[3] = { (uint32_t)f->handle, (uint32_t)buf, len };

    return seek(f, at) && semihost(SYS_READ, args) == 0;
}

static bool file_write(const flash_file_t *f, uint32_t at, const void *buf, uint32_t len)
{
    const volatile uint32_t args[3] = { (uint32_t)f->handle, (uint32_t)buf, len };

    return seek(f, at) && semihost(SYS_WRITE, args) == 0;
}

static flash_file_t *file_of(const iotc_flash_t *flash)
{
    return (flash_file_t *)flash->ctx;
}

static uint8_t erased[256];   /* 0xff: flash_file_open() fills it */
static const uint8_t zeros[256];

/* len bytes at `at`, each from fill, a buffer of 256. */
static bool fill(const flash_file_t *f, uint32_t at, uint32_t len, const uint8_t *with)
{
    for (uint32_t done = 0; done < len; done += sizeof(erased)) {
        uint32_t n = len - done < sizeof(erased) ? len - done : (uint32_t)sizeof(erased);

        if (!file_write(f, at + done, with, n)) {
            return false;
        }
    }
    return true;
}

static bool in_range(const iotc_flash_t *flash, uint32_t page, uint32_t off, uint32_t len)
{
    return page < flash->pages && off % FLASH_FILE_ROW == 0U && len % FLASH_FILE_ROW == 0U && len > 0U &&
           off <= FLASH_FILE_PAGE && len <= FLASH_FILE_PAGE - off;
}

/* The power, for a program or an erase: false at the cut, which stops
 * the firmware once the caller has done what the cut leaves. */
static bool powered(flash_file_t *f)
{
    f->ops++;
    return f->cut_at == 0U || f->ops != f->cut_at;
}

static int flash_read(const iotc_flash_t *flash, uint32_t page, uint32_t off, void *buf, uint32_t len)
{
    const flash_file_t *f = file_of(flash);

    if (!in_range(flash, page, off, len)) {
        return LFS_ERR_INVAL;
    }
    return file_read(f, page * FLASH_FILE_PAGE + off, buf, len) ? 0 : LFS_ERR_IO;
}

static int flash_prog(const iotc_flash_t *flash, uint32_t page, uint32_t off, const void *buf, uint32_t len)
{
    flash_file_t *f = file_of(flash);
    uint8_t row[FLASH_FILE_ROW];
    uint32_t at = page * FLASH_FILE_PAGE + off;

    if (!in_range(flash, page, off, len)) {
        return LFS_ERR_INVAL;
    }
    if (f->failing) {
        return LFS_ERR_IO;
    }
    /* The chip programs a row once between erases. */
    for (uint32_t r = 0; r < len; r += FLASH_FILE_ROW) {
        if (!file_read(f, at + r, row, sizeof(row))) {
            return LFS_ERR_IO;
        }
        if (memcmp(row, erased, sizeof(row)) != 0) {
            f->refused++;
            return LFS_ERR_INVAL;
        }
    }
    if (!powered(f)) {
        (void)fill(f, at, len, zeros);   /* cut mid-program: its rows' ECC fails */
        board_exit(FLASH_FILE_CUT_EXIT);
    }
    return file_write(f, at, buf, len) ? 0 : LFS_ERR_IO;
}

static int flash_erase(const iotc_flash_t *flash, uint32_t page)
{
    flash_file_t *f = file_of(flash);

    if (page >= flash->pages) {
        return LFS_ERR_INVAL;
    }
    if (f->failing) {
        return LFS_ERR_IO;
    }
    if (!powered(f)) {
        board_exit(FLASH_FILE_CUT_EXIT);   /* cut before: the page as it was */
    }
    return fill(f, page * FLASH_FILE_PAGE, FLASH_FILE_PAGE, erased) ? 0 : LFS_ERR_IO;
}

bool flash_file_open(flash_file_t *f, const char *path, uint32_t pages, uint32_t cut_at, bool failing)
{
    volatile uint32_t args[3] = { (uint32_t)path, MODE_RB_PLUS, (uint32_t)strlen(path) };
    volatile uint32_t len_args[1];

    memset(f, 0, sizeof(*f));
    memset(erased, 0xff, sizeof(erased));
    f->cut_at = cut_at;
    f->failing = failing;
    f->flash.page_size = FLASH_FILE_PAGE;
    f->flash.pages = pages;
    f->flash.row_size = FLASH_FILE_ROW;
    f->flash.read = flash_read;
    f->flash.prog = flash_prog;
    f->flash.erase = flash_erase;
    f->flash.ctx = f;
    f->handle = semihost(SYS_OPEN, args);
    if (f->handle == -1) {
        args[1] = MODE_WB_PLUS;   /* none yet: a new flash */
        f->handle = semihost(SYS_OPEN, args);
        if (f->handle == -1) {
            return false;
        }
    }
    len_args[0] = (uint32_t)f->handle;
    if (semihost(SYS_FLEN, len_args) != (int)(pages * FLASH_FILE_PAGE)) {
        return fill(f, 0, pages * FLASH_FILE_PAGE, erased);   /* erased, as from the factory */
    }
    return true;
}

void flash_file_close(const flash_file_t *f)
{
    const volatile uint32_t args[1] = { (uint32_t)f->handle };

    (void)semihost(SYS_CLOSE, args);
}
