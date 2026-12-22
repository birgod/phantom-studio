#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhProcess.hpp>
#include <plugin/PhPlugin.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include <scripting/PhScriptingServer.hpp>
#include "PhGoLanguage.hpp"
#include "PhGoPackages.hpp"

#include <filesystem>
#include <memory>

// Go scripting: the language and the project's modules, over the `go` of this
// machine. Each build of a project's scripts brings a Go runtime of its own
// (PhScriptLibrary).
class PhGoPlugin : public PhPlugin {
public:
  bool initialize() override {
    const std::string go = PhProcess::findProgram("go", PH_GO);
    auto *scripting = PhEngine::instance().findSubsystem<PhScriptingServer>();
    if (!scripting) {
      PH_LOG_WARN("Go: no scripting server to register with");
      return false;
    }
    _language = std::make_shared<PhGoLanguage>(go, runtimeDir());
    scripting->registerLanguage(_language);

    // A project may already be open: this plugin was enabled after it.
    if (auto *server =
            PhEngine::instance().findSubsystem<PhScriptPackageServer>()) {
      _packages = std::make_shared<PhGoPackages>(go, runtimeDir());
      server->addBackend(_packages);
      server->sync(_packages->language());
    }
    return true;
  }

  void finalize() override {
    if (_packages) {
      if (auto *server =
              PhEngine::instance().findSubsystem<PhScriptPackageServer>())
        server->removeBackend(_packages->language());
      _packages.reset();
    }
    if (!_language)
      return;
    if (auto *scripting =
            PhEngine::instance().findSubsystem<PhScriptingServer>())
      scripting->unregisterLanguage(_language->name());
    _language.reset();
  }

private:
  // The source tree's while there is one, so that an edit to it takes effect on
  // the next build of a script; the bundled copy anywhere else. By what is in
  // it: a folder at the same path is not the tree.
  static std::string runtimeDir() {
    std::error_code ec;
    const std::string source = PH_GO_RUNTIME_DIR;
    if (std::filesystem::exists(std::filesystem::path(source) / "go.mod", ec))
      return source;
    return (PhFilePath::pluginRoot("Go") / "go").string();
  }

  std::shared_ptr<PhGoLanguage> _language;
  std::shared_ptr<PhGoPackages> _packages;
};

PH_REGISTER_PLUGIN(PhGoPlugin)
