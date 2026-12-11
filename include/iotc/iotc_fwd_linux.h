/*
 * lean-c-iot-client: the forwarding module's Linux part (src/fwd/fwd_linux.c):
 * the local socket, given to the Linux PAL's wait, and the local file
 * (FWD-33, api/schemas/fwd-local.schema.json). docs/api-design.md,
 * section 18.
 */
#ifndef IOTC_FWD_LINUX_H
#define IOTC_FWD_LINUX_H

#include "iotc_fwd.h"

/* The local socket: Unix, or TCP to a loopback address (FWD-4),
 * non-blocking. Its fields are private. */
typedef struct {
    iotc_pal_t *pal;
    const char *broker;
    int fd;
} iotc_fwd_linux_t;

/* A transport for iotc_fwd_start() to cfg's broker, through l, whose
 * socket the PAL's wait watches. IOTC_E_ARG for a broker that isn't a Unix
 * socket or a loopback address. */
iotc_status_t iotc_fwd_linux_transport(iotc_fwd_linux_t *l, iotc_pal_t *pal,
                                       const iotc_fwd_config_t *cfg, iotc_fwd_transport_t *out);

/* Read the local file at path into buf, and from it cfg and its `fwd`
 * member, for iotc_fwd_set_rules(). The password comes from the file that
 * `password_file` names (FWD-33). cfg's strings point into buf, which must
 * last as long as the module. IOTC_E_NOT_FOUND, IOTC_E_TOO_LARGE, or
 * IOTC_E_FORMAT with *why. */
iotc_status_t iotc_fwd_linux_load(const char *path, char *buf, size_t len,
                                  iotc_fwd_config_t *cfg, iotc_json_t *fwd, iotc_fwd_why_t *why);

#endif /* IOTC_FWD_LINUX_H */
