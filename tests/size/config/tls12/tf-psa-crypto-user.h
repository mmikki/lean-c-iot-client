/* The code-size build without TLS 1.3, which alone needs HKDF. */
#include "../tls13/tf-psa-crypto-user.h"
#undef PSA_WANT_ALG_HKDF
#undef PSA_WANT_ALG_HKDF_EXTRACT
#undef PSA_WANT_ALG_HKDF_EXPAND
