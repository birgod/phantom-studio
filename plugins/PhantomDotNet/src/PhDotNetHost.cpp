#include "PhDotNetHost.hpp"

#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhSignalRouting.hpp>

#include <filesystem>
#include <vector>

#include <coreclr_delegates.h>
#include <hostfxr.h>
#include <nethost.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

// hostfxr speaks the platform's native character type: char on POSIX, wchar_t
// on Windows.
#if defined(_WIN32)
using HostString = std::wstring;
HostString toHostString(const std::string &text) {
  const int size =
      MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
  HostString out(size > 0 ? size - 1 : 0, L'\0');
  if (size > 0)
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, out.data(), size);
  return out;
}
#else
using HostString = std::string;
HostString toHostString(const std::string &text) { return text; }
#endif

} // namespace

struct PhDotNetHost::Impl {
  void *library = nullptr; // hostfxr
  hostfxr_initialize_for_runtime_config_fn initializeConfig = nullptr;
  hostfxr_get_runtime_delegate_fn getDelegate = nullptr;
  hostfxr_close_fn closeContext = nullptr;
  load_assembly_and_get_function_pointer_fn loadAssembly = nullptr;
  bool initialized = false;
  std::string diagnostic;

  bool loadHostfxr(const HostString &dotnetRoot) {
    // nethost tells us where hostfxr is; hostfxr then finds the runtime.
    char_t buffer[1024];
    size_t size = sizeof(buffer) / sizeof(char_t);
    get_hostfxr_parameters parameters{sizeof(get_hostfxr_parameters), nullptr,
                                      dotnetRoot.c_str()};
    if (get_hostfxr_path(buffer, &size,
                         dotnetRoot.empty() ? nullptr : &parameters) != 0) {
      diagnostic = "Could not locate hostfxr; is the .NET runtime installed?";
      return false;
    }

#if defined(_WIN32)
    library = ::LoadLibraryW(buffer);
#else
    library = ::dlopen(buffer, RTLD_LAZY | RTLD_LOCAL);
#endif
    if (!library) {
      diagnostic = "Could not load hostfxr";
      return false;
    }

    const auto symbol = [this](const char *name) {
#if defined(_WIN32)
      return reinterpret_cast<void *>(
          ::GetProcAddress(static_cast<HMODULE>(library), name));
#else
      return ::dlsym(library, name);
#endif
    };

    initializeConfig =
        reinterpret_cast<hostfxr_initialize_for_runtime_config_fn>(
            symbol("hostfxr_initialize_for_runtime_config"));
    getDelegate = reinterpret_cast<hostfxr_get_runtime_delegate_fn>(
        symbol("hostfxr_get_runtime_delegate"));
    closeContext = reinterpret_cast<hostfxr_close_fn>(symbol("hostfxr_close"));

    if (!initializeConfig || !getDelegate || !closeContext) {
      diagnostic = "hostfxr is missing the entry points this needs";
      return false;
    }
    return true;
  }
};

PhDotNetHost::PhDotNetHost() : _impl(std::make_unique<Impl>()) {}

PhDotNetHost::~PhDotNetHost() = default;

bool PhDotNetHost::initialize(const std::string &runtimeConfigPath,
                              const std::filesystem::path &dotnetRoot) {
  if (_impl->initialized)
    return true;
  if (!std::filesystem::exists(runtimeConfigPath)) {
    _impl->diagnostic = "Runtime config not found: " + runtimeConfigPath;
    return false;
  }
  const HostString root = dotnetRoot.empty()
                              ? HostString()
                              : toHostString(PhFilePath::toUtf8(dotnetRoot));
  if (!_impl->loadHostfxr(root))
    return false;

  // The runtime of that root, not one of the machine's: hostfxr would
  // otherwise look in the global install locations.
  const HostString config = toHostString(runtimeConfigPath);
  const hostfxr_initialize_parameters parameters{
      sizeof(hostfxr_initialize_parameters), nullptr, root.c_str()};
  hostfxr_handle context = nullptr;
  int result = _impl->initializeConfig(
      config.c_str(), root.empty() ? nullptr : &parameters, &context);
  // A positive result is "started, but with a caveat" (e.g. already
  // initialized); only a negative one is a failure.
  if (result < 0 || !context) {
    _impl->diagnostic =
        "The .NET runtime this needs is not installed (hostfxr code " +
        std::to_string(result) + ")";
    if (context)
      _impl->closeContext(context);
    return false;
  }

  void *loader = nullptr;
  // What starts CoreCLR.
  phStartRuntime([&] {
    result = _impl->getDelegate(
        context, hdt_load_assembly_and_get_function_pointer, &loader);
  });
  _impl->closeContext(context);

  if (result != 0 || !loader) {
    _impl->diagnostic = "Could not get the assembly loader from the runtime";
    return false;
  }

  _impl->loadAssembly =
      reinterpret_cast<load_assembly_and_get_function_pointer_fn>(loader);
  _impl->initialized = true;
  return true;
}

bool PhDotNetHost::isInitialized() const { return _impl->initialized; }

const std::string &PhDotNetHost::diagnostic() const {
  return _impl->diagnostic;
}

void *PhDotNetHost::resolveFunction(const std::string &assemblyPath,
                                    const std::string &typeName,
                                    const std::string &methodName) {
  if (!_impl->initialized)
    return nullptr;

  const HostString assembly = toHostString(assemblyPath);
  const HostString type = toHostString(typeName);
  const HostString method = toHostString(methodName);

  void *function = nullptr;
  // Not a delegate type name: this sentinel is what says "the method carries
  // [UnmanagedCallersOnly]". Passing a delegate name instead fails with
  // E_INVALIDARG, which is what happened before.
  const int result =
      _impl->loadAssembly(assembly.c_str(), type.c_str(), method.c_str(),
                          UNMANAGEDCALLERSONLY_METHOD, nullptr, &function);
  if (result != 0 || !function) {
    PH_LOG_ERROR("Could not resolve {}::{} in {} (code {})", typeName,
                 methodName, assemblyPath, result);
    return nullptr;
  }
  return function;
}
