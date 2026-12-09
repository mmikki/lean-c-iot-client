/*
 * The measurement firmware's crypto configuration (IOTC_FW_MEASURE): the
 * firmware's, with the pool's use counted. The counters change no block
 * header, so the pool fills as a product's does.
 */
#include "../tf-psa-crypto-user.h"
#define MBEDTLS_MEMORY_DEBUG
