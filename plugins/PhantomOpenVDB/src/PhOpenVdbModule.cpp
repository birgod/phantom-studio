// Keeps this module mapped for the rest of the process once OpenVDB has run in
// it. Blosc, which it compresses with, has fork() call it, and TBB's threads
// sleep on in its library: unmapped, the next process started or the next of
// them to wake would crash. Apart from PhOpenVdbPlugin.cpp so that <windows.h>
// stays out of OpenVDB's headers.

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

void phOpenVdbPinModule() {
  static const bool pinned = [] {
#ifdef _WIN32
    HMODULE self = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                  GET_MODULE_HANDLE_EX_FLAG_PIN,
                              reinterpret_cast<LPCWSTR>(&phOpenVdbPinModule),
                              &self) != 0;
#else
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void *>(&phOpenVdbPinModule), &info) ||
        !info.dli_fname)
      return false;
    // The extra reference is the point: it is never closed.
    return dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE) !=
           nullptr;
#endif
  }();
  (void)pinned;
}
