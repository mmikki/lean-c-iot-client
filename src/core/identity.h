/*
 * The device's identity (architecture, section 6; api-design.md, section
 * 13). src/identity/ implements it on PKCS#11, with the IDevID's key in the
 * token; the core's unit tests link tests/unit/fake_identity.c instead,
 * as they link the plain transport.
 *
 * Mbed TLS's PSA crypto is global, and so is the token's session: one
 * identity per program, like one client per loop task (api-design.md,
 * section 12, decision 2). Opening it again closes the one before.
 */
#ifndef IOTC_IDENTITY_H
#define IOTC_IDENTITY_H

#include "iotc/iotc.h"

/* From iotc_init(): open the token, read the IDevID and its CA
 * certificates, and check that they can work (ID-12; architecture, section
 * 6.3). Sets c->serial. IOTC_OK, or IOTC_E_IDENTITY with an
 * identity.failed log event that says why. The identity's state is its
 * own, static: there is one per program. */
iotc_status_t iotc_identity_open(iotc_t *c);

#endif /* IOTC_IDENTITY_H */
