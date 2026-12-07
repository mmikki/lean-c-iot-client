/* Code-size build: config/default, with what a board without POSIX lacks. */
#include "../../../config/default/mbedtls-user.h"

#undef MBEDTLS_NET_C      /* the TCP/IP stack's sockets */
#undef MBEDTLS_TIMING_C   /* the PAL's clock */
