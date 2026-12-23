/* The model an image is for (IOTC_BOOT_MODEL, firmware/CMakeLists.txt): both
 * MCUboot and the firmware refuse one for another. */
#include <string.h>

#include "bootutil/mcuboot_uuid.h"

fih_ret boot_uuid_init(void)
{
    return FIH_SUCCESS;
}

fih_ret boot_uuid_cid_match(uint32_t image_id, const struct image_uuid *uuid_cid)
{
    static const struct image_uuid ours = { { IOTC_BOOT_MODEL } };

    if (image_id == 0U && memcmp(uuid_cid->raw, ours.raw, sizeof(ours.raw)) == 0) {
        FIH_RET(FIH_SUCCESS);
    }
    FIH_RET(FIH_FAILURE);
}
