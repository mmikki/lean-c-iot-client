/*
 * The unit tests' Mbed TLS configuration: the default (../trim) with server
 * code, so the tests run a TLS server in the same process, on the fake PAL's
 * socket (api-design.md, section 13, decision 2). Never for a product.
 */
#include "../trim/mbedtls-user.h"

#define MBEDTLS_SSL_SRV_C
