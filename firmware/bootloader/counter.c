/* The security counter (counter.h), for MCUboot too (its security_cnt.h). */
#include "counter.h"

#include <string.h>

#include "board.h"
#include "bootutil/security_cnt.h"
#include "chip_flash.h"

#define PAGE (CHIP_COUNTER / CHIP_PAGE)

typedef struct {
    uint32_t value;
    uint32_t check;    /* ~value */
    uint32_t value2;   /* again: one row holds both */
    uint32_t check2;
} row_t;

_Static_assert(sizeof(row_t) == CHIP_ROW, "a raise is one row");

/* The highest value, and where the next row goes: CHIP_PAGE when it is full. */
static bool look(uint32_t *value, uint32_t *next)
{
    row_t r, blank;

    memset(&blank, 0xff, sizeof(blank));
    *value = 0;
    *next = 0;
    for (uint32_t off = 0; off < CHIP_PAGE; off += CHIP_ROW) {
        if (chip_flash.read(&chip_flash, PAGE, off, &r, sizeof(r)) != 0) {
            return false;
        }
        if (memcmp(&r, &blank, sizeof(r)) == 0) {
            continue;
        }
        *next = off + CHIP_ROW;   /* also after a row that a power cut spoiled */
        if (r.check == ~r.value && r.value2 == r.value && r.check2 == r.check && r.value > *value) {
            *value = r.value;
        }
    }
    return true;
}

bool counter_get(uint32_t *value, bool *room)
{
    uint32_t next;

    if (!look(value, &next)) {
        return false;
    }
    *room = next < CHIP_PAGE;
    return true;
}

/* --- MCUboot's ---------------------------------------------------------------- */

fih_ret boot_nv_security_counter_init(void)
{
    return FIH_SUCCESS;
}

fih_ret boot_nv_security_counter_get(uint32_t image_id, fih_int *security_cnt)
{
    uint32_t value;
    bool room;

    if (image_id != 0U || !counter_get(&value, &room) || value > (uint32_t)INT32_MAX) {
        FIH_RET(FIH_FAILURE);
    }
    *security_cnt = fih_int_encode((int)value);
    FIH_RET(FIH_SUCCESS);
}

/* A row that refuses is passed over. If none takes it, the number stays, and
 * this says that all is well: otherwise MCUboot starts nothing, ever, though
 * it has just checked a version that was confirmed. Such a device can't shut
 * out the older ones, but it runs, and can be updated. */
int32_t boot_nv_security_counter_update(uint32_t image_id, uint32_t img_security_cnt)
{
    static const char stays[] = "boot: the counter can't be raised, so it stays\n";
    const row_t r = { img_security_cnt, ~img_security_cnt, img_security_cnt, ~img_security_cnt };
    uint32_t value, next;

    if (image_id != 0U || img_security_cnt > (uint32_t)INT32_MAX || !look(&value, &next)) {
        return -1;
    }
    for (; value < img_security_cnt && next < CHIP_PAGE; next += CHIP_ROW) {
        uint32_t unused;

        if (chip_flash.prog(&chip_flash, PAGE, next, &r, sizeof(r)) == 0 && !look(&value, &unused)) {
            return -1;
        }
    }
    if (value < img_security_cnt) {
        board_write(stays, sizeof(stays) - 1U);
    }
    return 0;
}

fih_ret boot_nv_security_counter_is_update_possible(uint32_t image_id, uint32_t img_security_cnt)
{
    uint32_t value, next;

    if (image_id == 0U && look(&value, &next) && img_security_cnt <= (uint32_t)INT32_MAX &&
        (img_security_cnt <= value || next < CHIP_PAGE)) {
        FIH_RET(FIH_SUCCESS);
    }
    FIH_RET(FIH_FAILURE);
}
