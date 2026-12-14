/*
 * The registration (REG-9, REG-10, REG-11): v, req, serial, and the
 * sections client, platform, the application's, and config, in that order,
 * as api/schemas/register.schema.json's example has them.
 */
#include <string.h>

#include "reg_private.h"

static const char *const reserved[IOTC_REG_OWN_MEMBERS] = { "v", "req", "serial", "client", "platform", "config" };

bool iotc_reg_name_ok(const char *name)
{
    size_t len;

    if (name == NULL || !(name[0] >= 'a' && name[0] <= 'z')) {
        return false;
    }
    len = strlen(name);
    if (len > 32U) {
        return false;
    }
    for (size_t i = 1; i < len; i++) {
        char ch = name[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) {
            return false;
        }
    }
    return true;
}

bool iotc_reg_reserved(const char *name)
{
    for (size_t i = 0; i < IOTC_REG_OWN_MEMBERS; i++) {
        if (strcmp(name, reserved[i]) == 0) {
            return true;
        }
    }
    return false;
}

/* The client's section: what the cloud needs to talk to it (CFG-9). */
static void write_client(const iotc_reg_t *r, iotc_json_writer_t *w)
{
    iotc_conn_info_t info;

    iotc_module_conn_info(r->c, &info);
    iotc_json_str(w, "version", IOTC_VERSION);
    iotc_json_str(w, "mqtt", info.mqtt_version == 4U ? "3.1.1" : "5");
    /* Known once a handshake is over: always, on the connection that
     * registers. */
    if (info.tls_version == 0x0304U) {
        iotc_json_str(w, "tls", "1.3");
    } else if (info.tls_version == 0x0303U) {
        iotc_json_str(w, "tls", "1.2");
    }
    iotc_json_u32(w, "max_packet", info.max_packet);
}

/* Each domain's version (CFG-4): the client's, then the application's. */
static void write_config(iotc_reg_t *r, iotc_json_writer_t *w)
{
    for (size_t i = 0; i < IOTC_REG_OWN_DOMAINS + r->cfg.n_domains; i++) {
        void *ctx;
        iotc_json_str(w, iotc_reg_domain(r, i, &ctx)->name, r->version[i]);
    }
}

iotc_status_t iotc_reg_write(iotc_reg_t *r, size_t *len, const char **section)
{
    iotc_json_writer_t w;
    iotc_json_writer_t before;
    iotc_status_t status;

    iotc_json_begin(&w, r->payload, sizeof(r->payload));
    iotc_json_u32(&w, "v", 1U);
    iotc_json_str(&w, "req", r->req);
    iotc_json_str(&w, "serial", iotc_serial(r->c));

    *section = "client";
    iotc_json_obj(&w, "client");
    write_client(r, &w);
    iotc_json_end(&w);
    if (iotc_json_status(&w) != IOTC_OK) {
        return IOTC_E_TOO_LARGE;
    }

    /* A platform that knows nothing leaves the section out. */
    *section = "platform";
    before = w;
    iotc_json_obj(&w, "platform");
    status = pal_device_info(iotc_module_pal(r->c), &w);
    if (iotc_json_status(&w) != IOTC_OK) {
        return IOTC_E_TOO_LARGE;
    }
    if (status != IOTC_OK) {
        return status;
    }
    if (iotc_json_empty(&w)) {
        w = before;
    } else {
        iotc_json_end(&w);
    }

    for (size_t i = 0; i < r->cfg.n_sections; i++) {
        const iotc_reg_section_t *s = &r->cfg.sections[i];

        *section = s->name;
        iotc_json_obj(&w, s->name);
        status = s->write(&w, s->ctx);
        iotc_json_end(&w);
        if (iotc_json_status(&w) != IOTC_OK) {
            return IOTC_E_TOO_LARGE;
        }
        if (status != IOTC_OK) {
            return status;
        }
    }

    *section = "config";
    iotc_json_obj(&w, "config");
    if (r->cfg.config != NULL) {   /* another configuration model's */
        status = r->cfg.config(&w, r->cfg.config_ctx);
        if (status != IOTC_OK && iotc_json_status(&w) == IOTC_OK) {
            return status;
        }
    } else {
        write_config(r, &w);
    }
    iotc_json_end(&w);
    return iotc_json_finish(&w, len);
}
