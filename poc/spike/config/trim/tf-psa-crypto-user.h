/*
 * Spike: a trimmed crypto configuration (MEM-1, MEM-2), for the TLS side in
 * mbedtls-user.h: ECDSA and ECDH on P-256, AES-128-GCM, SHA-256, and the
 * TLS 1.2 PRF and TLS 1.3 HKDF on it.
 */

/* The IDevID key is a PSA built-in key (driver/iotc_p11_driver.h). */
#define MBEDTLS_PSA_CRYPTO_BUILTIN_KEYS

/* Counting calloc/free, to measure Mbed TLS's heap (src/heap.c, MEM-1). */
#define MBEDTLS_PLATFORM_MEMORY

/* --- Algorithms: what TLS needs for the suites in mbedtls-user.h ---------- */
#undef PSA_WANT_ALG_CBC_NO_PADDING
#undef PSA_WANT_ALG_CBC_PKCS7
#undef PSA_WANT_ALG_CCM
#undef PSA_WANT_ALG_CCM_STAR_NO_TAG
#undef PSA_WANT_ALG_CMAC
#undef PSA_WANT_ALG_CFB
#undef PSA_WANT_ALG_CHACHA20_POLY1305
#undef PSA_WANT_ALG_CTR
#undef PSA_WANT_ALG_DETERMINISTIC_ECDSA   /* the token signs */
#undef PSA_WANT_ALG_ECB_NO_PADDING
#undef PSA_WANT_ALG_FFDH
#undef PSA_WANT_ALG_JPAKE
#undef PSA_WANT_ALG_MD5
#undef PSA_WANT_ALG_OFB
#undef PSA_WANT_ALG_PBKDF2_HMAC
#undef PSA_WANT_ALG_PBKDF2_AES_CMAC_PRF_128
#undef PSA_WANT_ALG_RIPEMD160
#undef PSA_WANT_ALG_RSA_OAEP
#undef PSA_WANT_ALG_RSA_PKCS1V15_CRYPT
#undef PSA_WANT_ALG_RSA_PKCS1V15_SIGN
#undef PSA_WANT_ALG_RSA_PSS
#undef PSA_WANT_ALG_SHA_1
#undef PSA_WANT_ALG_SHA_224
#undef PSA_WANT_ALG_SHA_384
#undef PSA_WANT_ALG_SHA_512
#undef PSA_WANT_ALG_SHA3_224
#undef PSA_WANT_ALG_SHA3_256
#undef PSA_WANT_ALG_SHA3_384
#undef PSA_WANT_ALG_SHA3_512
#undef PSA_WANT_ALG_STREAM_CIPHER
#undef PSA_WANT_ALG_TLS12_PSK_TO_MS
#undef PSA_WANT_ALG_TLS12_ECJPAKE_TO_PMS
#undef PSA_WANT_ALG_SHAKE128
#undef PSA_WANT_ALG_SHAKE256

/* --- Curves: P-256 only ------------------------------------------------- */
#undef PSA_WANT_ECC_BRAINPOOL_P_R1_256
#undef PSA_WANT_ECC_BRAINPOOL_P_R1_384
#undef PSA_WANT_ECC_BRAINPOOL_P_R1_512
#undef PSA_WANT_ECC_MONTGOMERY_255
#undef PSA_WANT_ECC_MONTGOMERY_448
#undef PSA_WANT_ECC_SECP_K1_256
#undef PSA_WANT_ECC_SECP_R1_384
#undef PSA_WANT_ECC_SECP_R1_521
#undef PSA_WANT_DH_RFC7919_2048
#undef PSA_WANT_DH_RFC7919_3072
#undef PSA_WANT_DH_RFC7919_4096
#undef PSA_WANT_DH_RFC7919_6144
#undef PSA_WANT_DH_RFC7919_8192

/* --- Key types ---------------------------------------------------------- */
#undef PSA_WANT_KEY_TYPE_PASSWORD
#undef PSA_WANT_KEY_TYPE_PASSWORD_HASH
#undef PSA_WANT_KEY_TYPE_ARIA
#undef PSA_WANT_KEY_TYPE_CAMELLIA
#undef PSA_WANT_KEY_TYPE_CHACHA20
#undef PSA_WANT_KEY_TYPE_DH_PUBLIC_KEY
#undef PSA_WANT_KEY_TYPE_RSA_PUBLIC_KEY
#undef PSA_WANT_KEY_TYPE_ECC_KEY_PAIR_DERIVE
#undef PSA_WANT_KEY_TYPE_RSA_KEY_PAIR_BASIC
#undef PSA_WANT_KEY_TYPE_RSA_KEY_PAIR_IMPORT
#undef PSA_WANT_KEY_TYPE_RSA_KEY_PAIR_EXPORT
#undef PSA_WANT_KEY_TYPE_RSA_KEY_PAIR_GENERATE
#undef PSA_WANT_KEY_TYPE_DH_KEY_PAIR_BASIC
#undef PSA_WANT_KEY_TYPE_DH_KEY_PAIR_IMPORT
#undef PSA_WANT_KEY_TYPE_DH_KEY_PAIR_EXPORT
#undef PSA_WANT_KEY_TYPE_DH_KEY_PAIR_GENERATE

/* --- Modules nothing uses ------------------------------------------------- */
#undef MBEDTLS_SELF_TEST
#undef MBEDTLS_LMS_C
#undef MBEDTLS_NIST_KW_C
#undef MBEDTLS_PKCS5_C
#undef MBEDTLS_PK_PARSE_EC_EXTENDED
#undef MBEDTLS_PK_PARSE_EC_COMPRESSED
#undef MBEDTLS_PEM_WRITE_C
#undef MBEDTLS_HMAC_DRBG_C                /* PSA's RNG is CTR_DRBG */
#undef MBEDTLS_FS_IO                      /* the PAL reads files */
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C       /* no persistent keys: the key is in the token */
#undef MBEDTLS_PSA_ITS_FILE_C

/* --- Smaller, not faster ---------------------------------------------- */
#define MBEDTLS_AES_ROM_TABLES                /* AES tables in flash, not 8 KB of RAM */
#define MBEDTLS_AES_FEWER_TABLES
#define MBEDTLS_SHA256_SMALLER

/* --- No copies of callers' buffers ---------------------------------------- */
/* PSA copies every input and output buffer by default, in case it is
 * memory shared with another security domain. TLS's record encryption then
 * allocates a temporary copy as large as the record space (MBEDTLS_SSL_OUT_
 * CONTENT_LEN): measured on the Cortex-M3, the largest share of the heap
 * peak after the record buffers. Here PSA runs in the client's own task and
 * memory, so nothing is shared. MUST be off where PSA calls cross a trust
 * boundary (TF-M; then the copies are on the secure side). */
#define MBEDTLS_PSA_ASSUME_EXCLUSIVE_BUFFERS
