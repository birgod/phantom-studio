/* Appended to TF-PSA-Crypto's default configuration, in the library's build
 * and in everything that includes its headers (the recipe defines
 * TF_PSA_CRYPTO_USER_CONFIG_FILE for both): the options change the layout of
 * the library's structures, so both sides must read the same ones.
 *
 * Threading. Since 4.0 every random number, TLS's included, comes from the one
 * process-wide PSA generator, and without MBEDTLS_THREADING_C nothing guards
 * it: two threads making HTTPS requests at once would share a DRBG state
 * unlocked. POSIX has a built-in implementation; Windows has none, so the
 * library takes one at run time (MBEDTLS_THREADING_ALT, threading_alt.h). */
#define MBEDTLS_THREADING_C
#if defined(_WIN32)
#define MBEDTLS_THREADING_ALT
#else
#define MBEDTLS_THREADING_PTHREAD
#endif
