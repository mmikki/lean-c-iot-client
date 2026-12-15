/*
 * The code-size build with the registration module (tests/size,
 * IOTC_SIZE_REG): a device's use of it with the simple configuration
 * model, an application section and one domain of its own, so the linker keeps what a product with the module
 * would. Its own file, so the map shows the module's state apart from the
 * client's (REG-1).
 */
#include <string.h>

#include "iotc/iotc_cfg_simple.h"
#include "iotc/iotc_reg.h"
#include "size_reg.h"

static iotc_reg_t reg;
static iotc_cfg_simple_t simple;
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

static void on_cfg_event(void *ctx, const iotc_cfg_event_t *e)
{
    (void)ctx;
    result = (int)e->result;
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
    iotc_cfg_simple_config_t scfg;
    iotc_reg_config_t cfg;

    memset(&scfg, 0, sizeof(scfg));
    scfg.domains = domains;
    scfg.n_domains = 1;
    scfg.on_event = on_cfg_event;
    memset(&cfg, 0, sizeof(cfg));
    cfg.sections = sections;
    cfg.n_sections = 1;
    cfg.model = iotc_cfg_simple_model(&simple);
    cfg.on_event = on_reg_event;
    if (iotc_cfg_simple_init(&simple, c, &scfg) == IOTC_OK && iotc_reg_init(&reg, c, &cfg) == IOTC_OK) {
        result = (int)iotc_reg_state(&reg);
    }
}
