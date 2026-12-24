/* The security counter in the firmware, for MCUboot's check of a new image
 * (its security_cnt.h): what the boot loader told (handover.h). Without its
 * word nothing is refused here for the counter, so that the device stays
 * updatable: the boot loader still starts nothing below its own. */
#include "bootutil/security_cnt.h"
#include "handover.h"

static handover_t told(void)
{
    handover_t h = { 0, true };

    (void)handover_get(&h);
    return h;
}

fih_ret boot_nv_security_counter_init(void)
{
    return FIH_SUCCESS;
}

fih_ret boot_nv_security_counter_get(uint32_t image_id, fih_int *security_cnt)
{
    const handover_t h = told();

    if (image_id != 0U || h.counter > (uint32_t)INT32_MAX) {
        FIH_RET(FIH_FAILURE);
    }
    *security_cnt = fih_int_encode((int)h.counter);
    FIH_RET(FIH_SUCCESS);
}

/* Only the boot loader raises it. */
int32_t boot_nv_security_counter_update(uint32_t image_id, uint32_t img_security_cnt)
{
    (void)image_id;
    (void)img_security_cnt;
    return -1;
}

fih_ret boot_nv_security_counter_is_update_possible(uint32_t image_id, uint32_t img_security_cnt)
{
    const handover_t h = told();

    if (image_id == 0U && img_security_cnt <= (uint32_t)INT32_MAX && (img_security_cnt <= h.counter || h.room)) {
        FIH_RET(FIH_SUCCESS);
    }
    FIH_RET(FIH_FAILURE);
}
