#include "PhDotNetHost.hpp"
#include "PhDotNetInterop.hpp"

#include <PhLog.hpp>
#include <PhObject.hpp>
#include <PhPlugin.hpp>

#include <filesystem>
#include <memory>

namespace {

// Where the managed assembly was built. Baked in by CMake so the plugin does
// not have to guess at a path relative to a binary that may have moved.
#ifndef PH_DOTNET_MANAGED_DIR
#define PH_DOTNET_MANAGED_DIR ""
#endif

using RuntimeVersionFn = char *(*)();
using FreeStringFn = void (*)(char *);
using InstallFn = void (*)(const PhDotNetHostApi *);
using DescribeObjectFn = char *(*)(void *);

std::unique_ptr<PhDotNetHost> g_host;

} // namespace

class PhDotNetPlugin : public PhPlugin {
public:
  bool initialize() override {
    namespace fs = std::filesystem;
    const fs::path managed(PH_DOTNET_MANAGED_DIR);
    const fs::path assembly = managed / "PhantomDotNet.dll";
    const fs::path config = managed / "PhantomDotNet.runtimeconfig.json";

    g_host = std::make_unique<PhDotNetHost>();
    if (!g_host->initialize(config.string())) {
      // Not fatal: the editor runs fine without C# scripting, and saying why
      // is more useful than refusing to load.
      PH_LOG_WARN("DotNet: {}", g_host->diagnostic());
      g_host.reset();
      return true;
    }

    const std::string bridge = "Phantom.DotNet.Bridge, PhantomDotNet";
    auto version = reinterpret_cast<RuntimeVersionFn>(
        g_host->resolveFunction(assembly.string(), bridge, "RuntimeVersion"));
    auto freeString = reinterpret_cast<FreeStringFn>(
        g_host->resolveFunction(assembly.string(), bridge, "FreeString"));

    auto install = reinterpret_cast<InstallFn>(
        g_host->resolveFunction(assembly.string(), bridge, "Install"));

    if (!version || !freeString || !install) {
      PH_LOG_WARN("DotNet: the runtime started but the bridge did not answer");
      return true;
    }

    // Hand over the engine's function table before anything else managed runs.
    install(phDotNetHostApi());

    char *text = version();
    PH_LOG_INFO("DotNet runtime {} hosted", text ? text : "?");
    if (text)
      freeString(text);

    // Prove the boundary both ways: managed code reads a reflected property
    // off a native object and hands the result back as a string.
    if (auto describe = reinterpret_cast<DescribeObjectFn>(
            g_host->resolveFunction(assembly.string(), bridge,
                                    "DescribeObject"))) {
      PhObject probe;
      probe.setName("interop-probe");
      char *described = describe(&probe);
      PH_LOG_INFO("DotNet interop: {}", described ? described : "?");
      if (described)
        freeString(described);
    }
    return true;
  }

  void finalize() override {
    // CoreCLR stays for the life of the process; only our handle goes.
    g_host.reset();
  }
};

PH_REGISTER_PLUGIN(PhDotNetPlugin)
