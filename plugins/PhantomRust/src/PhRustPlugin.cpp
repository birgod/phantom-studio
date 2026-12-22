#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhProcess.hpp>
#include <plugin/PhPlugin.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include <scripting/PhScriptingServer.hpp>
#include "PhRustLanguage.hpp"
#include "PhRustPackages.hpp"

#include <filesystem>
#include <memory>

#ifndef PH_CARGO
#define PH_CARGO ""
#endif

// Where the crates that ship with the plugin live: `phantom` (the runtime a
// script depends on) and `phantom-macro`.
#ifndef PH_RUST_CRATE_DIR
#define PH_RUST_CRATE_DIR ""
#endif

// Rust scripting.
//
// There is no runtime to start and no interpreter to keep alive: a project's
// scripts are a shared library the domain loads when there is one to load.
// The plugin registers the language and the project's crates.
class PhRustPlugin : public PhPlugin {
public:
  bool initialize() override {
    const std::string cargo = PhProcess::findProgram("cargo", PH_CARGO);
    auto *scripting = PhEngine::instance().findSubsystem<PhScriptingServer>();
    if (!scripting) {
      PH_LOG_WARN("Rust: no scripting server to register with");
      return false;
    }
    _language = std::make_shared<PhRustLanguage>(cargo, crateDir());
    scripting->registerLanguage(_language);

    // A project may already be open: this plugin was enabled after it.
    if (auto *server =
            PhEngine::instance().findSubsystem<PhScriptPackageServer>()) {
      _packages = std::make_shared<PhRustPackages>(cargo, crateDir());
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
    // The libraries a session loaded stay mapped. Unmapping them here would be
    // no safer than unmapping them earlier, and the process is ending anyway.
  }

private:
  // Where the `phantom` and `phantom-macro` crates are, for the manifest a
  // project's scripts compile against.
  //
  // The source tree first, then the bundled copy. A developer build has both,
  // and editing the runtime crate should take effect on the next script build
  // rather than on the next time the plugin's C++ happens to relink -- which is
  // what deciding by the copy would mean. On any other machine the source path
  // does not exist and the bundle is the only answer. By what is in it: a
  // folder at the same path is not the tree.
  static std::string crateDir() {
    std::error_code ec;
    const std::string source = PH_RUST_CRATE_DIR;
    if (!source.empty() &&
        std::filesystem::exists(std::filesystem::path(source) / "Cargo.toml",
                                ec))
      return source;
    const std::filesystem::path bundled =
        PhFilePath::pluginRoot("Rust") / "crate";
    return std::filesystem::is_directory(bundled, ec) ? bundled.string()
                                                      : std::string();
  }

  std::shared_ptr<PhRustLanguage> _language;
  std::shared_ptr<PhRustPackages> _packages;
};

PH_REGISTER_PLUGIN(PhRustPlugin)
