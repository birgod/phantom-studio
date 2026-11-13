// Keeps this module mapped for the rest of the process once Fast DDS has run
// in it: it leaves threads (logging, shared-memory watchdogs, the timed-event
// service) and static state behind that unmapping would pull out from under
// them. Apart from PhDdsDomain.cpp so that <windows.h> stays out of Fast
// DDS's headers.

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

void phDdsPinModule() {
  static const bool pinned = [] {
#ifdef _WIN32
    HMODULE self = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                  GET_MODULE_HANDLE_EX_FLAG_PIN,
                              reinterpret_cast<LPCWSTR>(&phDdsPinModule),
                              &self) != 0;
#else
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void *>(&phDdsPinModule), &info) ||
        !info.dli_fname)
      return false;
    // The extra reference is the point: it is never closed.
    return dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE) !=
           nullptr;
#endif
  }();
  (void)pinned;
}
