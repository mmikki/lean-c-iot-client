/* The two places for the firmware, as MCUboot's flash areas (flash_map_backend.h). */
#include "flash_map_backend/flash_map_backend.h"

#include <string.h>

#include "chip_flash.h"
#include "mcuboot_config/mcuboot_config.h"

_Static_assert(MCUBOOT_MAX_IMG_SECTORS == CHIP_PLACE_SIZE / CHIP_PAGE, "MCUboot's sectors are the place's pages");
_Static_assert(MCUBOOT_BOOT_MAX_ALIGN == CHIP_ROW, "MCUboot writes whole rows");

static const struct flash_area areas[] = {
    { 0, 0, 0, CHIP_PLACE_A },
    { 1, 0, CHIP_PLACE_A, CHIP_PLACE_SIZE },
    { 2, 0, CHIP_PLACE_B, CHIP_PLACE_SIZE },
};
#define N_AREAS (sizeof(areas) / sizeof(areas[0]))

static bool inside(const struct flash_area *fa, uint32_t off, uint32_t len)
{
    return off <= fa->fa_size && len <= fa->fa_size - off;
}

int flash_area_open(uint8_t id, const struct flash_area **fa)
{
    if (id >= N_AREAS) {
        return -1;
    }
    *fa = &areas[id];
    return 0;
}

void flash_area_close(const struct flash_area *fa)
{
    (void)fa;
}

/* From anywhere, any length: the flash itself is read in whole rows, as many
 * as a page still has. */
int flash_area_read(const struct flash_area *fa, uint32_t off, void *dst, uint32_t len)
{
    uint8_t row[CHIP_ROW] = { 0 };
    uint8_t *out = dst;

    if (!inside(fa, off, len)) {
        return -1;
    }
    while (len > 0U) {
        uint32_t at = fa->fa_off + off;
        uint32_t skip = at % CHIP_ROW;
        uint32_t n = CHIP_ROW - skip < len ? CHIP_ROW - skip : len;
        int rc;

        if (skip == 0U && len >= CHIP_ROW) {
            n = len - len % CHIP_ROW;
            n = n < CHIP_PAGE - at % CHIP_PAGE ? n : CHIP_PAGE - at % CHIP_PAGE;
            rc = chip_flash.read(&chip_flash, at / CHIP_PAGE, at % CHIP_PAGE, out, n);
        } else {
            rc = chip_flash.read(&chip_flash, at / CHIP_PAGE, at % CHIP_PAGE - skip, row, sizeof(row));
            memcpy(out, &row[skip], n);
        }
        if (rc != 0) {
            return rc;
        }
        out += n;
        off += n;
        len -= n;
    }
    return 0;
}

int flash_area_write(const struct flash_area *fa, uint32_t off, const void *src, uint32_t len)
{
    const uint8_t *in = src;

    if (!inside(fa, off, len) || off % CHIP_ROW != 0U || len % CHIP_ROW != 0U) {
        return -1;
    }
    while (len > 0U) {
        uint32_t at = fa->fa_off + off;
        uint32_t room = CHIP_PAGE - at % CHIP_PAGE;
        uint32_t n = room < len ? room : len;
        int rc = chip_flash.prog(&chip_flash, at / CHIP_PAGE, at % CHIP_PAGE, in, n);

        if (rc != 0) {
            return rc;
        }
        in += n;
        off += n;
        len -= n;
    }
    return 0;
}

int flash_area_erase(const struct flash_area *fa, uint32_t off, uint32_t len)
{
    if (!inside(fa, off, len) || off % CHIP_PAGE != 0U || len % CHIP_PAGE != 0U) {
        return -1;
    }
    for (uint32_t done = 0; done < len; done += CHIP_PAGE) {
        int rc = chip_flash.erase(&chip_flash, (fa->fa_off + off + done) / CHIP_PAGE);

        if (rc != 0) {
            return rc;
        }
    }
    return 0;
}

uint32_t flash_area_align(const struct flash_area *fa)
{
    (void)fa;
    return CHIP_ROW;
}

uint8_t flash_area_erased_val(const struct flash_area *fa)
{
    (void)fa;
    return 0xff;
}

int flash_area_get_sector(const struct flash_area *fa, off_t off, struct flash_sector *fs)
{
    if (off < 0 || (uint32_t)off >= fa->fa_size) {
        return -1;
    }
    fs->fs_off = (uint32_t)off - (uint32_t)off % CHIP_PAGE;
    fs->fs_size = CHIP_PAGE;
    return 0;
}

/* *count: how many sectors has room for, then how many there are. */
int flash_area_get_sectors(int id, uint32_t *count, struct flash_sector *sectors)
{
    uint32_t n;

    if (id < 0 || (size_t)id >= N_AREAS) {
        return -1;
    }
    n = areas[id].fa_size / CHIP_PAGE;
    if (n > *count) {
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) {
        sectors[i].fs_off = i * CHIP_PAGE;
        sectors[i].fs_size = CHIP_PAGE;
    }
    *count = n;
    return 0;
}

int flash_area_id_from_multi_image_slot(int image, int slot)
{
    return image == 0 && (slot == 0 || slot == 1) ? slot + 1 : -1;
}

int flash_area_id_from_image_slot(int slot)
{
    return flash_area_id_from_multi_image_slot(0, slot);
}

int flash_area_id_to_multi_image_slot(int image, int id)
{
    return image == 0 && (id == 1 || id == 2) ? id - 1 : -1;
}

int flash_device_base(uint8_t device, uintptr_t *base)
{
    if (device != 0U) {
        return -1;
    }
    *base = 0;
    return 0;
}
