/*
 * The measurement build's crypto configuration (IOTC_MEASURE): the
 * default's (../trim), with the pool's peak counted. The counters change
 * no block header, so the pool fills as a product's does.
 */
#include "../trim/tf-psa-crypto-user.h"
#define MBEDTLS_MEMORY_DEBUG
