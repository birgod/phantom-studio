#include "plugin/PhPluginBundle.hpp"

#include <filesystem>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

std::filesystem::path moduleOf(const void *address) {
#if defined(_WIN32)
  HMODULE handle = nullptr;
  wchar_t name[MAX_PATH];
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(address), &handle) &&
      GetModuleFileNameW(handle, name, MAX_PATH) > 0)
    return name;
#else
  Dl_info info{};
  if (dladdr(address, &info) && info.dli_fname)
    return info.dli_fname;
#endif
  return {};
}

} // namespace

std::string phModuleDirOf(const void *address) {
  const std::filesystem::path module = moduleOf(address);
  if (module.empty())
    return {};
  const auto bundle = module.parent_path().parent_path().parent_path();
  std::error_code ec;
  return std::filesystem::exists(bundle / "plugin.toml", ec)
             ? module.parent_path().string()
             : std::string();
}

std::string phBundleDirOf(const void *address) {
  const std::string module = phModuleDirOf(address);
  return module.empty() ? std::string()
                        : std::filesystem::path(module)
                              .parent_path()
                              .parent_path()
                              .string();
}
