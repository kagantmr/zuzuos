/**
 * @file
 * @brief Changes to TF-PSA-Crypto's default configuration for zuzuOS.
 */

/* rndsvc is the random number generator: mbedtls_psa_external_get_random() in tls.c. */
#define MBEDTLS_PSA_CRYPTO_EXTERNAL_RNG
#undef MBEDTLS_PSA_BUILTIN_GET_ENTROPY
#undef MBEDTLS_CTR_DRBG_C

/* Keys are never stored. */
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C

#define MBEDTLS_PLATFORM_MS_TIME_ALT

#undef MBEDTLS_SELF_TEST
#undef MBEDTLS_LMS_C
#undef MBEDTLS_NIST_KW_C
