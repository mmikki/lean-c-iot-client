/* A microcontroller's flash, in a host file and in the code memory (chip_flash.h). */
#include "chip_flash.h"

#include <string.h>

#include "flash_file.h"

_Static_assert(CHIP_PAGE == FLASH_FILE_PAGE && CHIP_ROW == FLASH_FILE_ROW, "one chip, one kind of flash");

static flash_file_t file;
static uint32_t worn;   /* 0: nothing */
static bool hidden;     /* what is before place A */

/* The code memory at an address of the chip: they are the same here. */
static uint8_t *memory(uint32_t page, uint32_t off)
{
    return (uint8_t *)(uintptr_t)(page * CHIP_PAGE + off);
}

/* The boot loader itself is in the first pages, loaded by QEMU: like a
 * write-protected one, they are never written. */
static bool writable(uint32_t page)
{
    return page >= (hidden ? CHIP_PLACE_A : CHIP_BOOT_SIZE) / CHIP_PAGE && page < CHIP_PAGES;
}

static int chip_read(const iotc_flash_t *f, uint32_t page, uint32_t off, void *buf, uint32_t len)
{
    (void)f;
    if (hidden && page < CHIP_PLACE_A / CHIP_PAGE) {
        memset(buf, 0, len);
        return 0;
    }
    return file.flash.read(&file.flash, page, off, buf, len);
}

static int chip_prog(const iotc_flash_t *f, uint32_t page, uint32_t off, const void *buf, uint32_t len)
{
    const uint32_t at = page * CHIP_PAGE + off;
    int rc;

    (void)f;
    if (!writable(page) || worn == CHIP_WORN_ALL || (worn >= at && worn < at + len)) {
        return -1;
    }
    rc = file.flash.prog(&file.flash, page, off, buf, len);
    if (rc == 0) {
        memcpy(memory(page, off), buf, len);
    }
    return rc;
}

static int chip_erase(const iotc_flash_t *f, uint32_t page)
{
    int rc;

    (void)f;
    if (!writable(page) || worn == CHIP_WORN_ALL) {
        return -1;
    }
    rc = file.flash.erase(&file.flash, page);
    if (rc == 0) {
        memset(memory(page, 0), 0xff, CHIP_PAGE);
    }
    return rc;
}

const iotc_flash_t chip_flash = {
    .page_size = CHIP_PAGE,
    .pages = CHIP_PAGES,
    .row_size = CHIP_ROW,
    .read = chip_read,
    .prog = chip_prog,
    .erase = chip_erase,
    .ctx = NULL,
};

bool chip_flash_open(const char *path, uint32_t cut_at, bool boot_loader)
{
    hidden = !boot_loader;
    if (!flash_file_open(&file, path, CHIP_PAGES, cut_at, false)) {
        return false;
    }
    for (uint32_t p = CHIP_PLACE_A / CHIP_PAGE; boot_loader && p < CHIP_PAGES; p++) {
        if (file.flash.read(&file.flash, p, 0, memory(p, 0), CHIP_PAGE) != 0) {
            return false;
        }
    }
    return true;
}

void chip_flash_worn(uint32_t at)
{
    worn = at;
}

void chip_flash_close(void)
{
    flash_file_close(&file);
}
