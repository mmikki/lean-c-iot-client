/*
 * The PKCS#11 software token on PSA (Q-2; api-design.md, section 17, 7c),
 * for a device with no secure element: the client's IDevID key, its
 * certificate and CA certificates, as a factory leaves them in a
 * provisioning area (area.h). A product with a secure element or a TPM
 * uses its own PKCS#11 library instead; the client sees no difference.
 *
 * It does what the client asks of a token (src/identity/p11.c) and no
 * more:
 * - one slot per area, its token labelled as the area says, with a user
 *   PIN if the area has one; read-only sessions only;
 * - the key, a private-key object: it becomes a PSA key that can sign and
 *   can't be exported (ID-3), at its first signing, and the private key
 *   attributes are never shown; CKM_ECDSA over a SHA-256 hash (and
 *   SHA-384, where the build has it);
 * - the certificates, objects whose CKA_VALUE is their DER;
 * - nothing writable (ID-4): read-write sessions are refused, and every
 *   function that would change the token or let a key out is
 *   CKR_FUNCTION_NOT_SUPPORTED (function_list.c).
 *
 * The area stands in for the device's secure storage: on a real board it
 * is in flash that only the firmware reads. The token keeps pointers into
 * it, so it must stay mapped.
 *
 *     iotc_token_add(iotc_token_area, AREA_BOARD_SIZE);
 *     pc.pkcs11_get_function_list = (...)C_GetFunctionList;  // the FreeRTOS PAL
 *
 * Signing re-enters PSA: the client's opaque driver (iotc_p11_driver.h)
 * calls C_Sign inside psa_sign_hash(), and C_Sign calls psa_sign_hash() on
 * the token's key, which PoC-1 found Mbed TLS allows (R-9).
 *
 * On Linux, for the unit tests, it is a shared library (IOTC_TOKEN_FILES):
 * C_Initialize reads each file in the directory $IOTC_TOKEN_AREAS as a
 * slot, and PSA is that of the program that loads it.
 */
#ifndef IOTC_TOKEN_H
#define IOTC_TOKEN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <p11-kit/pkcs11.h>

#include "area.h"

/* The token area's tags (tests/firmware/area.py writes them). */
enum {
    TOKEN_LABEL = 1,    /* the token's label, at most 32 bytes */
    TOKEN_PIN = 2,      /* the user PIN; none: no login */
    TOKEN_KEY = 3,      /* a label's length (1 byte), the label, the private scalar */
    TOKEN_CERT = 4      /* a label's length (1 byte), the label, the DER */
};

#ifndef IOTC_TOKEN_SLOTS
#define IOTC_TOKEN_SLOTS 1
#endif
#define IOTC_TOKEN_CERTS 8   /* certificates in a token */

/* Before C_Initialize: a slot for the token in this area. false if it
 * isn't a token area, or there is no room for another slot. */
bool iotc_token_add(const uint8_t *base, size_t size);

#endif /* IOTC_TOKEN_H */
