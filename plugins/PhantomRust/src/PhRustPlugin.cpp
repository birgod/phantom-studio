#include "PhRustLanguage.hpp"

#include <PhEngine.hpp>
#include <PhLog.hpp>
#include <PhPlugin.hpp>
#include <PhScriptingServer.hpp>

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
// The plugin owns nothing but the language registration: there is no runtime to
// start and no interpreter to keep alive, because a project's scripts are a
// shared library the domain loads when there is one to load. That is the whole
// difference from the Python and .NET plugins, and it is why this file is
// short.
class PhRustPlugin : public PhPlugin {
public:
  bool initialize() override {
    auto *scripting =
        PhEngine::getInstance().getSubsystem<PhScriptingServer>();
    if (!scripting) {
      PH_LOG_WARN("Rust: no scripting server to register with");
      return false;
    }
    _language = std::make_shared<PhRustLanguage>(PH_CARGO, PH_RUST_CRATE_DIR);
    scripting->registerLanguage(_language);
    return true;
  }

  void finalize() override {
    if (!_language)
      return;
    if (auto *scripting =
            PhEngine::getInstance().getSubsystem<PhScriptingServer>())
      scripting->unregisterLanguage(_language->getName());
    _language.reset();
    // The libraries a session loaded stay mapped. Unmapping them here would be
    // no safer than unmapping them earlier, and the process is ending anyway.
  }

private:
  std::shared_ptr<PhRustLanguage> _language;
};

PH_REGISTER_PLUGIN(PhRustPlugin)
