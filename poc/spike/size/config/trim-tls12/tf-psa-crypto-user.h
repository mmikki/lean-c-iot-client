/* Code-size build: config/trim without TLS 1.3, which alone needs HKDF. */
#include "../trim/tf-psa-crypto-user.h"

#undef PSA_WANT_ALG_HKDF
#undef PSA_WANT_ALG_HKDF_EXTRACT
#undef PSA_WANT_ALG_HKDF_EXPAND
