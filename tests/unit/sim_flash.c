/* The simulated flash (sim_flash.h). */
#include <string.h>

#include "lfs.h"
#include "sim_flash.h"

static sim_flash_t *sim_of(const iotc_flash_t *f)
{
    return (sim_flash_t *)f->ctx;
}

static bool in_range(uint32_t page, uint32_t off, uint32_t len)
{
    return page < SIM_FLASH_PAGES && off % SIM_FLASH_ROW == 0U && len % SIM_FLASH_ROW == 0U && len > 0U &&
           off <= SIM_FLASH_PAGE && len <= SIM_FLASH_PAGE - off;
}

/* A program or an erase: whether it goes ahead, as the cut says. */
static bool power(sim_flash_t *s, sim_cut_t *cut)
{
    if (s->off) {
        return false;
    }
    s->ops++;
    if (s->cut_at != 0 && s->ops == s->cut_at) {
        *cut = s->cut;
        s->off = true;
        return true;   /* the caller does as much of it as the cut lets */
    }
    *cut = SIM_CUT_AFTER;
    return true;
}

static int sim_read(const iotc_flash_t *f, uint32_t page, uint32_t off, void *buf, uint32_t len)
{
    sim_flash_t *s = sim_of(f);

    if (s->off) {
        return LFS_ERR_IO;
    }
    if (!in_range(page, off, len)) {
        s->misuse++;
        return LFS_ERR_INVAL;
    }
    memcpy(buf, &s->data[page][off], len);
    for (uint32_t r = off / SIM_FLASH_ROW; r < (off + len) / SIM_FLASH_ROW; r++) {
        if (s->unreadable[page][r]) {
            /* The ECC's double error, as the driver gives it. */
            memset((uint8_t *)buf + (r * SIM_FLASH_ROW - off), 0, SIM_FLASH_ROW);
        }
    }
    return 0;
}

static int sim_prog(const iotc_flash_t *f, uint32_t page, uint32_t off, const void *buf, uint32_t len)
{
    sim_flash_t *s = sim_of(f);
    sim_cut_t cut;
    uint32_t first = off / SIM_FLASH_ROW;
    uint32_t rows = len / SIM_FLASH_ROW;

    if (!in_range(page, off, len)) {
        s->misuse++;
        return LFS_ERR_INVAL;
    }
    for (uint32_t r = first; r < first + rows; r++) {
        if (s->programmed[page][r] || s->unreadable[page][r]) {
            s->misuse++;   /* the chip programs a row once per erase */
            return LFS_ERR_INVAL;
        }
    }
    if (!power(s, &cut)) {
        return LFS_ERR_IO;
    }
    s->programs++;
    switch (cut) {
    case SIM_CUT_BEFORE:
    case SIM_CUT_DURING_OLD:
        return LFS_ERR_IO;
    case SIM_CUT_DURING_BAD:
        for (uint32_t r = first; r < first + rows; r++) {
            s->unreadable[page][r] = true;
        }
        return LFS_ERR_IO;
    case SIM_CUT_DURING_NEW:
    case SIM_CUT_AFTER:
        memcpy(&s->data[page][off], buf, len);
        for (uint32_t r = first; r < first + rows; r++) {
            s->programmed[page][r] = true;
        }
        return cut == SIM_CUT_AFTER && !s->off ? 0 : LFS_ERR_IO;
    }
    return LFS_ERR_IO;
}

static void erased(sim_flash_t *s, uint32_t page)
{
    memset(s->data[page], 0xff, SIM_FLASH_PAGE);
    memset(s->programmed[page], 0, sizeof(s->programmed[page]));
    memset(s->unreadable[page], 0, sizeof(s->unreadable[page]));
}

static int sim_erase(const iotc_flash_t *f, uint32_t page)
{
    sim_flash_t *s = sim_of(f);
    sim_cut_t cut;

    if (page >= SIM_FLASH_PAGES) {
        s->misuse++;
        return LFS_ERR_INVAL;
    }
    if (!power(s, &cut)) {
        return LFS_ERR_IO;
    }
    s->erases++;
    switch (cut) {
    case SIM_CUT_BEFORE:
    case SIM_CUT_DURING_OLD:
        return LFS_ERR_IO;
    case SIM_CUT_DURING_BAD:
        memset(s->unreadable[page], 1, sizeof(s->unreadable[page]));
        return LFS_ERR_IO;
    case SIM_CUT_DURING_NEW:
    case SIM_CUT_AFTER:
        erased(s, page);
        return cut == SIM_CUT_AFTER && !s->off ? 0 : LFS_ERR_IO;
    }
    return LFS_ERR_IO;
}

void sim_flash_init(sim_flash_t *f)
{
    memset(f, 0, sizeof(*f));
    for (uint32_t p = 0; p < SIM_FLASH_PAGES; p++) {
        erased(f, p);
    }
    f->flash.page_size = SIM_FLASH_PAGE;
    f->flash.pages = SIM_FLASH_PAGES;
    f->flash.row_size = SIM_FLASH_ROW;
    f->flash.read = sim_read;
    f->flash.prog = sim_prog;
    f->flash.erase = sim_erase;
    f->flash.ctx = f;
}

void sim_flash_power_on(sim_flash_t *f)
{
    f->off = false;
    f->ops = 0;
    f->cut_at = 0;
}
