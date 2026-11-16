#include "network/PhTls.hpp"

#include <mbedtls/threading.h>
#include <psa/crypto.h>

#if defined(_WIN32)
#include <windows.h>

namespace {

// Mbed TLS's threading on Windows, which has no implementation of its own
// (see the mbedtls recipe's ph_tf_psa_crypto_config.h): a slim reader/writer
// lock taken exclusively, and a condition variable. Neither needs destroying.
static_assert(sizeof(mbedtls_platform_mutex_t) == sizeof(SRWLOCK));
static_assert(sizeof(mbedtls_platform_condition_variable_t) ==
              sizeof(CONDITION_VARIABLE));

SRWLOCK *lockOf(mbedtls_platform_mutex_t *mutex) {
  return reinterpret_cast<SRWLOCK *>(mutex);
}

CONDITION_VARIABLE *condOf(mbedtls_platform_condition_variable_t *cond) {
  return reinterpret_cast<CONDITION_VARIABLE *>(cond);
}

int mutexInit(mbedtls_platform_mutex_t *mutex) {
  InitializeSRWLock(lockOf(mutex));
  return 0;
}

void mutexDestroy(mbedtls_platform_mutex_t *) {}

int mutexLock(mbedtls_platform_mutex_t *mutex) {
  AcquireSRWLockExclusive(lockOf(mutex));
  return 0;
}

int mutexUnlock(mbedtls_platform_mutex_t *mutex) {
  ReleaseSRWLockExclusive(lockOf(mutex));
  return 0;
}

int condInit(mbedtls_platform_condition_variable_t *cond) {
  InitializeConditionVariable(condOf(cond));
  return 0;
}

void condDestroy(mbedtls_platform_condition_variable_t *) {}

int condSignal(mbedtls_platform_condition_variable_t *cond) {
  WakeConditionVariable(condOf(cond));
  return 0;
}

int condBroadcast(mbedtls_platform_condition_variable_t *cond) {
  WakeAllConditionVariable(condOf(cond));
  return 0;
}

int condWait(mbedtls_platform_condition_variable_t *cond,
             mbedtls_platform_mutex_t *mutex) {
  return SleepConditionVariableSRW(condOf(cond), lockOf(mutex), INFINITE, 0)
             ? 0
             : MBEDTLS_ERR_THREADING_USAGE_ERROR;
}

// Installed as the engine is loaded, on the thread loading it: the library
// must have its threading before any other call, and cpp-httplib makes its
// first whenever a TLS connection first needs one.
[[maybe_unused]] const bool installed = [] {
  mbedtls_threading_set_alt(mutexInit, mutexDestroy, mutexLock, mutexUnlock,
                            condInit, condDestroy, condSignal, condBroadcast,
                            condWait);
  return true;
}();

} // namespace
#endif

bool phTlsInitialize() {
  static const bool ready = psa_crypto_init() == PSA_SUCCESS;
  return ready;
}
