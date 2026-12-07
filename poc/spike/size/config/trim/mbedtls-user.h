/* Code-size build: config/trim, with what a board without POSIX lacks. */
#include "../../../config/trim/mbedtls-user.h"

#undef MBEDTLS_NET_C      /* the TCP/IP stack's sockets */
#undef MBEDTLS_TIMING_C   /* the PAL's clock */
