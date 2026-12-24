#include "PhUsdLibrary.hpp"

#include <core/PhLog.hpp>

#include <pxr/base/plug/plugin.h>
#include <pxr/base/plug/registry.h>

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

void phUsdPinModule() {
  static const bool pinned = [] {
#ifdef _WIN32
    HMODULE self = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                  GET_MODULE_HANDLE_EX_FLAG_PIN,
                              reinterpret_cast<LPCWSTR>(&phUsdPinModule),
                              &self) != 0;
#else
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void *>(&phUsdPinModule), &info) ||
        !info.dli_fname)
      return false;
    // The extra reference is the point: it is never closed.
    return dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE) !=
           nullptr;
#endif
  }();
  if (!pinned)
    PH_LOG_WARN("PhUsdPlugin: could not keep the module loaded; turning the "
                "plugin off and on again may crash");
}

bool phUsdHasSchemas() {
  return static_cast<bool>(
      pxr::PlugRegistry::GetInstance().GetPluginWithName("usdGeom"));
}
