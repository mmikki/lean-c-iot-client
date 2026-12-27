/*
 * The code-size build with the health report (tests/size,
 * IOTC_SIZE_HEALTH): a device's use of it, its work and one problem, so
 * the linker keeps what a product with it would. Its own file, so the map
 * shows its state apart from the client's.
 */
#include <string.h>

#include "iotc/iotc_health.h"
#include "size_health.h"

static iotc_health_t health;

void size_health_init(iotc_t *c)
{
    iotc_health_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    if (iotc_health_init(&health, c, &cfg) == IOTC_OK) {
        iotc_health_work(&health, 1, 1);
        (void)iotc_health_problem(&health, "sensor_read", true);
    }
}
