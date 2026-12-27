/*
 * The code-size build with the health report (tests/size,
 * IOTC_SIZE_HEALTH): a device's use of it, its work and one problem, and
 * with IOTC_SIZE_MODEM all that a modem's driver calls, so the linker keeps
 * what a product with it would. Its own file, so the map
 * shows its state apart from the client's.
 */
#include <string.h>

#include "iotc/iotc_health.h"
#ifdef IOTC_SIZE_MODEM
#include "iotc/iotc_health_modem.h"
#endif
#include "size_health.h"

static iotc_health_t health;

#ifdef IOTC_SIZE_MODEM
static iotc_health_modem_t modem;

static void use_modem(void)
{
    iotc_health_modem_state_t now;
    iotc_health_signal_t levels;

    memset(&now, 0, sizeof(now));
    memset(&levels, 0, sizeof(levels));
    if (iotc_health_modem_init(&modem, &health) == IOTC_OK) {
        iotc_health_modem_state(&modem, &now);
        iotc_health_modem_refused(&modem, IOTC_HEALTH_LAYER_PDP, 26);
        iotc_health_modem_restarted(&modem);
        iotc_health_modem_signal(&modem, &levels);
        iotc_health_modem_data(&modem, 1, 1);
    }
}
#endif

void size_health_init(iotc_t *c)
{
    iotc_health_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    if (iotc_health_init(&health, c, &cfg) == IOTC_OK) {
        iotc_health_work(&health, 1, 1);
        (void)iotc_health_problem(&health, "sensor_read", true);
#ifdef IOTC_SIZE_MODEM
        use_modem();
#endif
    }
}
