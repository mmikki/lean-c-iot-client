/* The code-size build without TLS 1.3: MEM-2's configuration (TLS 1.2,
 * ECDSA P-256, MQTT 5). Without TLS 1.3 the peer's certificate need not be
 * kept (architecture, section 5). */
#include "../tls13/mbedtls-user.h"
#undef MBEDTLS_SSL_PROTO_TLS1_3
#undef MBEDTLS_SSL_TLS1_3_COMPATIBILITY_MODE
#undef MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_EPHEMERAL_ENABLED
#undef MBEDTLS_SSL_KEEP_PEER_CERTIFICATE
#undef MBEDTLS_SSL_CIPHERSUITES
#define MBEDTLS_SSL_CIPHERSUITES MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256
