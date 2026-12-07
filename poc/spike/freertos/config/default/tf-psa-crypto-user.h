/* Firmware: the code-size build's bare-metal configuration (size/config),
 * on a board without a wall clock: certificates' validity dates aren't
 * checked, as in PoC-1's firmware. A device sets its clock (SNTP or the
 * cloud's time) before it can check them. */
#include "../../../size/config/default/tf-psa-crypto-user.h"

#undef MBEDTLS_HAVE_TIME_DATE
