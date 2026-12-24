/*
 * The default crypto configuration (architecture, D-15; from the spike's
 * config/trim), for the TLS side in mbedtls-user.h: ECDSA and ECDH on
 * P-256, AES-128-GCM, SHA-256, and the TLS 1.2 PRF and TLS 1.3 HKDF on it.
 */


/* The IDevID key is a PSA built-in key (src/identity/iotc_p11_driver.h). */
#define MBEDTLS_PSA_CRYPTO_BUILTIN_KEYS

/* Certificate dates are checked against the PAL's wall-clock time, or the
 * build time before it has one (TLS-8): the TLS transport sets the
 * function. */
#define MBEDTLS_PLATFORM_TIME_ALT

/* Mbed TLS's memory from a fixed pool, set at build time (MEM-3, R-15). */
#define MBEDTLS_PLATFORM_MEMORY
#define MBEDTLS_MEMORY_BUFFER_ALLOC_C

/* The pool's blocks aligned for the pointers and size_t in its headers and
 * in what Mbed TLS keeps in them. Mbed TLS's default, 4, fits a 32-bit
 * device only: on a 64-bit one, such as the Raspberry Pi, every header and
 * block could be 4 bytes off, which the undefined behaviour sanitizer
 * refuses (upstream-issues.md, UP-16). 32-bit devices keep 4, and the pool
 * the same size. */
#include <stdint.h>
#if UINTPTR_MAX > 0xFFFFFFFFU
#define MBEDTLS_MEMORY_ALIGN_MULTIPLE 8
#endif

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
/* Elliptic curve tables half as large as by default (4): 1.7 KB less of the
 * pool at its peak, for a handshake that computes 2 to 3% longer (owner,
 * 2026-12-24; docs/memory.md, section 3). */
#define MBEDTLS_ECP_WINDOW_SIZE 3

/* PSA doesn't copy callers' buffers (owner, 2026-12-12; architecture,
 * R-12 and R-18). With the copies, decrypting a TLS record took two more
 * blocks of its size from the pool: a 16 KiB record needed 32 KB the pool
 * hasn't, and records over about 3.5 KB failed, with the connection. The
 * copies guard buffers that another party can change during the call,
 * across a trust boundary such as TF-M's; no build here has one, and the
 * client's buffers are its own. A build with TF-M, or with PSA in another
 * partition, must turn them back on, and size its pool for them. */
#define MBEDTLS_PSA_ASSUME_EXCLUSIVE_BUFFERS
