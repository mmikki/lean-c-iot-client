/*
 * PoC-1, part 3: corePKCS11's configuration for the FreeRTOS firmware with
 * Mbed TLS 3.6. The objects come from core_pkcs11_pal_ram.c.
 */
#ifndef CORE_PKCS11_CONFIG_H
#define CORE_PKCS11_CONFIG_H

#include "FreeRTOS.h"

/* The same allocator as Mbed TLS: newlib's, through heap_3. */
#define pkcs11configPKCS11_MALLOC          pvPortMalloc
#define pkcs11configPKCS11_FREE            vPortFree

#define pkcs11configMAX_LABEL_LENGTH       32
#define pkcs11configMAX_NUM_OBJECTS        6
#define pkcs11configMAX_SESSIONS           2

/* corePKCS11 finds objects by label only, so each object has its own. The
 * Mbed TLS port compares these labels when it creates key pairs, which the
 * client never does. */
#define pkcs11configLABEL_DEVICE_PRIVATE_KEY_FOR_TLS   "idevid"
#define pkcs11configLABEL_DEVICE_PUBLIC_KEY_FOR_TLS    "idevid-pub"
#define pkcs11configLABEL_DEVICE_CERTIFICATE_FOR_TLS   "idevid-cert"

#endif /* CORE_PKCS11_CONFIG_H */
