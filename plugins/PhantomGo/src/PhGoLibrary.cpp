#include "PhGoLibrary.hpp"

#include <os/PhFilePath.hpp>
#include <os/PhSignalRouting.hpp>

#include <cstdint>
#include <filesystem>
#include <format>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

void *openLibrary(const std::string &path, std::string &error) {
#ifdef _WIN32
  HMODULE handle = LoadLibraryExW(PhFilePath::fromUtf8(path).wstring().c_str(),
                                  nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!handle)
    error = std::format("LoadLibrary failed ({})", GetLastError());
  return handle;
#else
  // Every generation exports the same names: kept to itself, or a later one
  // would find an earlier one's.
  void *handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!handle) {
    const char *message = dlerror();
    error = message ? message : "unknown error";
    // Go takes some of what glibc sets aside for thread-local storage each
    // time, and there is no more of it to be had.
    if (error.find("static TLS") != std::string::npos)
      error = "the scripts were rebuilt too many times in this session; "
              "restart to go on";
  }
  return handle;
#endif
}

} // namespace

void *PhGoLibrary::findSymbol(const char *name) const {
#ifdef _WIN32
  return reinterpret_cast<void *>(
      GetProcAddress(static_cast<HMODULE>(_handle), name));
#else
  return dlsym(_handle, name);
#endif
}

std::shared_ptr<PhGoLibrary> PhGoLibrary::load(const std::string &path,
                                               std::string &diagnostic) {
  std::string error;
  std::shared_ptr<PhGoLibrary> library;
  phLoadRuntimeModule([&]() -> const void * {
    void *handle = openLibrary(path, error);
    if (!handle)
      return nullptr;
    std::shared_ptr<PhGoLibrary> opened(new PhGoLibrary);
    opened->_handle = handle;
    void *version = opened->findSymbol("ph_abi_version");
    if (!version) {
      error = "it exports no ph_abi_version";
      return nullptr;
    }
    // The first call into a Go library returns once its runtime is up.
    reinterpret_cast<uint32_t (*)()>(version)();
    library = std::move(opened);
    return version;
  });
  diagnostic = library ? std::string()
                       : std::format("Could not load {}: {}", path, error);
  return library;
}
