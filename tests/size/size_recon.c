/*
 * The code-size build with the registration module and the reconciled
 * configuration model (tests/size, IOTC_SIZE_RECON): a device's use of
 * them, an application section and one domain of its own, so the linker
 * keeps what a product with them would. Its own file, so the map shows
 * their state apart from the client's (REG-1, RCN-1).
 */
#include <string.h>

#include "iotc/iotc_recon.h"
#include "iotc/iotc_reg.h"
#include "size_reg.h"

static iotc_reg_t reg;
static iotc_recon_t recon;
static volatile int result;

static iotc_status_t app_section(iotc_json_writer_t *w, void *ctx)
{
    (void)ctx;
    iotc_json_str(w, "version", "1.0.0");
    return IOTC_OK;
}

static bool app_valid(void *ctx, uint32_t schema, const uint8_t *content, size_t len)
{
    (void)ctx;
    return schema == 1U && len != 0U && content[0] == 0xa0U;
}

static void app_apply(void *ctx, const uint8_t *content, size_t len)
{
    (void)ctx;
    result = (int)len + (int)content[0];
}

static void on_reg_event(void *ctx, const iotc_reg_event_t *e)
{
    (void)ctx;
    result = (int)e->type;
}

void size_reg_init(iotc_t *c)
{
    static const iotc_reg_section_t sections[] = { { "app", app_section, NULL } };
    static const iotc_recon_domain_t domains[] = { { "telemetry", 1, app_valid, app_apply, NULL, NULL, 0, NULL } };
    iotc_recon_config_t rc;
    iotc_reg_config_t cfg;

    memset(&rc, 0, sizeof(rc));
    rc.domains = domains;
    rc.n_domains = 1;
    memset(&cfg, 0, sizeof(cfg));
    cfg.sections = sections;
    cfg.n_sections = 1;
    cfg.model = iotc_recon_model(&recon);
    cfg.on_event = on_reg_event;
    if (iotc_recon_init(&recon, c, &rc) == IOTC_OK && iotc_reg_init(&reg, c, &cfg) == IOTC_OK) {
        result = (int)iotc_reg_state(&reg);
    }
}
