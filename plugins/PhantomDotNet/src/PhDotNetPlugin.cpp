#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <plugin/PhPlugin.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include <scripting/PhScriptingServer.hpp>
#include "PhCSharpLanguage.hpp"
#include "PhCSharpPackages.hpp"
#include "PhDotNetBridge.hpp"
#include "PhDotNetHost.hpp"
#include "PhDotNetInterop.hpp"

#include <filesystem>
#include <memory>

namespace {

// Where the managed assembly was built. Baked in by CMake so the plugin does
// not have to guess at a path relative to a binary that may have moved.
#ifndef PH_DOTNET_MANAGED_DIR
#define PH_DOTNET_MANAGED_DIR ""
#endif
#ifndef PH_DOTNET_CLI
#define PH_DOTNET_CLI ""
#endif

std::unique_ptr<PhDotNetHost> g_host;
std::unique_ptr<PhDotNetBridge> g_bridge;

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

    g_bridge = std::make_unique<PhDotNetBridge>();
    if (!g_bridge->resolve(*g_host, assembly.string())) {
      PH_LOG_WARN("DotNet: the runtime started but the bridge did not answer");
      g_bridge.reset();
      g_host.reset();
      return true;
    }
    phSetDotNetBridge(g_bridge.get());

    // Hand over the engine's function table before anything else managed runs.
    g_bridge->install(phDotNetHostApi());

    char *version = g_bridge->runtimeVersion();
    PH_LOG_INFO("DotNet runtime {} hosted", version ? version : "?");
    g_bridge->freeString(version);

    // The language is registered whether or not a project is open: the domain
    // is what needs one, and the server builds that on first use.
    if (auto *scripting =
            PhEngine::getInstance().findSubsystem<PhScriptingServer>()) {
      _language = std::make_shared<PhCSharpLanguage>();
      scripting->registerLanguage(_language);
    }

    // A project may already be open: this plugin was enabled after it.
    if (auto *server =
            PhEngine::getInstance().findSubsystem<PhScriptPackageServer>()) {
      _packages = std::make_shared<PhCSharpPackages>(PH_DOTNET_CLI);
      server->addBackend(_packages);
      server->sync(_packages->language());
    }
    return true;
  }

  void finalize() override {
    if (_packages) {
      if (auto *server =
              PhEngine::getInstance().findSubsystem<PhScriptPackageServer>())
        server->removeBackend(_packages->language());
      _packages.reset();
    }

    if (_language) {
      if (auto *scripting =
              PhEngine::getInstance().findSubsystem<PhScriptingServer>())
        scripting->unregisterLanguage(_language->getName());
      _language.reset();
    }

    // CoreCLR stays for the life of the process; only our handles go.
    phSetDotNetBridge(nullptr);
    g_bridge.reset();
    g_host.reset();
  }

private:
  std::shared_ptr<PhCSharpLanguage> _language;
  std::shared_ptr<PhCSharpPackages> _packages;
};

PH_REGISTER_PLUGIN(PhDotNetPlugin)
