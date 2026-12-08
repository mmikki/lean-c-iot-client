/*
 * The identity for the core's unit tests (src/core/identity.h), as the
 * plain transport stands in for TLS: no token, and a serial number that
 * fake_identity_serial sets. test_identity.c tests the real one.
 */
#include <string.h>

#include "fake_identity.h"
#include "identity.h"

const char *fake_identity_serial = FAKE_IDENTITY_SERIAL;

iotc_status_t iotc_identity_open(iotc_t *c)
{
    size_t len = strlen(fake_identity_serial);

    if (len > IOTC_SERIAL_MAX) {
        return IOTC_E_IDENTITY;
    }
    memcpy(c->serial, fake_identity_serial, len + 1U);
    return IOTC_OK;
}
