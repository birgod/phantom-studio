#ifndef PH_MBEDTLS_THREADING_ALT_H
#define PH_MBEDTLS_THREADING_ALT_H

/* The synchronisation types of MBEDTLS_THREADING_ALT, on Windows: a slim
 * reader/writer lock and a condition variable, each one pointer, as SRWLOCK
 * and CONDITION_VARIABLE are. Spelled as their layout so that windows.h is not
 * pulled into everything that includes the library. Whoever links the library
 * hands it the functions with mbedtls_threading_set_alt() before using it. */
typedef struct mbedtls_platform_mutex_t {
    void *lock;
} mbedtls_platform_mutex_t;

typedef struct mbedtls_platform_condition_variable_t {
    void *cond;
} mbedtls_platform_condition_variable_t;

#endif
