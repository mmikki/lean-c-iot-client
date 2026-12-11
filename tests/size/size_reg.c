/*
 * The code-size build with the registration module (tests/size,
 * IOTC_SIZE_REG): a device's use of it, an application section and one
 * domain of its own, so the linker keeps what a product with the module
 * would. Its own file, so the map shows the module's state apart from the
 * client's (REG-1).
 */
#include <string.h>

#include "iotc/iotc_reg.h"
#include "size_reg.h"

static iotc_reg_t reg;
static volatile int result;

static iotc_status_t app_section(iotc_json_writer_t *w, void *ctx)
{
    (void)ctx;
    iotc_json_str(w, "version", "1.0.0");
    return IOTC_OK;
}

static iotc_status_t app_check(void *ctx, const iotc_json_t *settings, iotc_cfg_when_t *when, const char **reason)
{
    uint32_t v;

    (void)ctx;
    *when = IOTC_CFG_NOW;
    *reason = "out of range";
    return iotc_json_get_u32(settings, "interval_s", &v);
}

static void app_apply(void *ctx, const iotc_json_t *settings, const char *version)
{
    uint32_t v = 0;

    (void)ctx;
    (void)version;
    (void)iotc_json_get_u32(settings, "interval_s", &v);
    result = (int)v;
}

static void on_reg_event(void *ctx, const iotc_reg_event_t *e)
{
    (void)ctx;
    result = (int)e->type;
}

void size_reg_init(iotc_t *c)
{
    static const iotc_reg_section_t sections[] = { { "app", app_section, NULL } };
    static const iotc_cfg_domain_t domains[] = { { "telemetry", app_check, app_apply, NULL, false } };
    iotc_reg_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.sections = sections;
    cfg.n_sections = 1;
    cfg.domains = domains;
    cfg.n_domains = 1;
    cfg.on_event = on_reg_event;
    if (iotc_reg_init(&reg, c, &cfg) == IOTC_OK) {
        result = (int)iotc_reg_state(&reg);
    }
}
