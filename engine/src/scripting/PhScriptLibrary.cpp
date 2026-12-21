#include "scripting/PhScriptLibrary.hpp"

#include "os/PhFilePath.hpp"
#include "scripting/PhScriptInterop.hpp"

#include <format>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

// Loading is done natively rather than through the engine's plugin path,
// because the two want opposite things. A plugin is mapped once and unmapped on
// shutdown; a script library is mapped many times and never unmapped, and must
// keep its symbols to itself so that generation 3 does not resolve generation
// 2's.
void *openLibrary(const std::string &path, std::string &error) {
#ifdef _WIN32
  HMODULE handle = LoadLibraryExW(PhFilePath::fromUtf8(path).wstring().c_str(),
                                  nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!handle)
    error = std::format("LoadLibrary failed ({})", GetLastError());
  return handle;
#else
  // RTLD_LOCAL is the important half: each generation exports the same symbol
  // names, and letting them into the global namespace would make which one a
  // later lookup finds a matter of load order.
  void *handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!handle) {
    if (const char *message = dlerror())
      error = message;
    // A Go library takes some of what glibc sets aside for thread-local
    // storage each time, and there is no more of it to be had.
    if (error.find("static TLS") != std::string::npos)
      error = "the scripts were rebuilt too many times in this session; "
              "restart to go on";
  }
  return handle;
#endif
}

void *findSymbol(void *handle, const char *name) {
#ifdef _WIN32
  return reinterpret_cast<void *>(
      GetProcAddress(static_cast<HMODULE>(handle), name));
#else
  return dlsym(handle, name);
#endif
}

} // namespace

std::shared_ptr<PhScriptLibrary>
PhScriptLibrary::load(const std::string &path, Kind kind,
                      std::string &diagnostic) {
  std::string error;
  void *handle = nullptr;
  if (kind == Kind::Runtime) {
    phLoadRuntimeModule([&]() -> const void * {
      handle = openLibrary(path, error);
      void *version = handle ? findSymbol(handle, "ph_abi_version") : nullptr;
      // The first call into a Go library returns once its runtime is up.
      if (version)
        reinterpret_cast<decltype(PhScriptLibraryApi::abiVersion)>(version)();
      return version;
    });
  } else {
    handle = openLibrary(path, error);
  }
  if (!handle) {
    diagnostic = std::format("Could not load {}: {}", path,
                             error.empty() ? "unknown error" : error);
    return nullptr;
  }

  // make_shared cannot reach the private constructor, and a public one would
  // let a library exist without an API resolved against it.
  std::shared_ptr<PhScriptLibrary> library(new PhScriptLibrary);
  library->_kind = kind;

  bool complete = true;
  const auto resolve = [&](auto &slot, const char *name) {
    using Fn = std::remove_reference_t<decltype(slot)>;
    slot = reinterpret_cast<Fn>(findSymbol(handle, name));
    if (!slot) {
      if (complete)
        diagnostic = std::format("{} exports no {}", path, name);
      complete = false;
    }
  };

  PhScriptLibraryApi &api = library->_api;
  resolve(api.abiVersion, "ph_abi_version");
  resolve(api.installHost, "ph_install_host");
  resolve(api.describe, "ph_describe");
  resolve(api.freeString, "ph_free_string");
  resolve(api.create, "ph_create");
  resolve(api.destroy, "ph_destroy");
  resolve(api.has, "ph_has");
  resolve(api.get, "ph_get");
  resolve(api.set, "ph_set");
  resolve(api.call, "ph_call");
  resolve(api.freeValue, "ph_free_value");
  if (!complete)
    return nullptr;

  // The audio surface is optional: a project with no signal classes exports
  // none of it, and asking for it would turn "this build has no DSP in it"
  // into a load failure. Resolved as a set, because half of it is no use.
  const auto resolveOptional = [&](auto &slot, const char *name) {
    using Fn = std::remove_reference_t<decltype(slot)>;
    slot = reinterpret_cast<Fn>(findSymbol(handle, name));
  };
  resolveOptional(api.audioIsProcessor, "ph_audio_is_processor");
  resolveOptional(api.audioCreate, "ph_audio_create");
  resolveOptional(api.audioDestroy, "ph_audio_destroy");
  resolveOptional(api.audioPrepare, "ph_audio_prepare");
  resolveOptional(api.audioProcess, "ph_audio_process");
  resolveOptional(api.audioReset, "ph_audio_reset");
  if (!api.audioIsProcessor || !api.audioCreate || !api.audioDestroy ||
      !api.audioProcess) {
    api.audioIsProcessor = nullptr;
    api.audioCreate = nullptr;
    api.audioDestroy = nullptr;
    api.audioPrepare = nullptr;
    api.audioProcess = nullptr;
    api.audioReset = nullptr;
  }

  // Asked before any struct crosses the boundary, because the answer decides
  // whether the structs mean anything. A version-only call takes no arguments
  // and returns an integer, so it is safe to make against a mismatched build.
  const uint32_t version = api.abiVersion();
  if (version != kPhScriptAbiVersion) {
    diagnostic = std::format(
        "{} was built against script ABI {}, this engine speaks {}. "
        "Rebuild the project's scripts.",
        path, version, kPhScriptAbiVersion);
    return nullptr;
  }

  api.installHost(phScriptHostApi(kind == Kind::Runtime));
  diagnostic.clear();
  return library;
}
