#include "PhPythonPlugin.hpp"

#include "reflection/PhReflection.hpp"
#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <plugin/PhPluginServer.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <serialization/PhArchive.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhPythonBindings.hpp"
#include "PhPythonLanguage.hpp"
#include "PhPythonPackages.hpp"
#include "PhPythonRuntime.hpp"
#include "PhPythonSettings.hpp"

#include <filesystem>
#include <memory>
#include <vector>

struct PhPythonPlugin::Impl {
  std::shared_ptr<PhPythonLanguage> language;
  std::shared_ptr<PhPythonPackages> packages;
  bool initialized = false;
};

PhPythonPlugin::PhPythonPlugin() : _impl(std::make_unique<Impl>()) {}

PhPythonPlugin::~PhPythonPlugin() = default;

namespace {

// Every plugin may ship a Python payload, not only this one: PhantomOpenCV can
// bundle helper modules and they become importable here. The engine keeps
// [extensions.*] opaque on purpose (see PLUGIN_DESIGN.md) -- this is the code
// that gives "python" its meaning, and it lives with the interpreter.
std::vector<std::string> collectSitePackages() {
  std::vector<std::string> paths;
  auto *plugins = PhEngine::getInstance().findSubsystem<PhPluginServer>();
  if (!plugins)
    return paths;

  for (const PhPluginInfo &info : plugins->plugins()) {
    // Only bundles that really loaded: a disabled or unresolved plugin's
    // payload has no business on sys.path.
    if (info.state != PhPluginState::Loaded &&
        info.state != PhPluginState::Active)
      continue;

    const std::string extension = plugins->extension(info.id, "python");
    if (extension.empty())
      continue;

    // A malformed extension table is that plugin's problem, not a reason to
    // leave the interpreter without the payloads that did parse.
    const PhArchive table =
        PhArchive::parse(extension, PhArchive::Format::TOML);
    const std::string relative = table.value("site_packages", "");
    if (relative.empty())
      continue;

    const auto directory = std::filesystem::path(info.bundleDir) / relative;
    std::error_code ec;
    if (std::filesystem::is_directory(directory, ec))
      paths.push_back(directory.string());
  }
  return paths;
}

} // namespace

bool PhPythonPlugin::initialize() {
  if (_impl->initialized)
    return false;

  try {
    // Where Python is and which packages it sees, before it starts.
    auto &engine = PhEngine::getInstance();
    const auto *settings = PhSettingsServer::section<PhPythonSettings>();
    PhPythonRuntime runtime;
    std::string why;
    if (!PhPythonRuntime::find(
            settings ? settings->installation : std::string(), runtime, why)) {
      PH_LOG_ERROR("Python: {}", why);
      return false;
    }
    if (!PhPythonBindings::initialize(runtime))
      return false;
    PH_LOG_INFO("Python: {}", runtime.description);
    PhPythonBindings::addSitePackages(collectSitePackages());
    // A project may already be open: this plugin was enabled after it.
    _impl->packages = std::make_shared<PhPythonPackages>(runtime.executable);
    if (auto *server = engine.findSubsystem<PhScriptPackageServer>())
      server->addBackend(_impl->packages);
    _impl->packages->settle();
    if (auto *server = engine.findSubsystem<PhScriptPackageServer>())
      server->sync(_impl->packages->language());

    _impl->language = std::make_shared<PhPythonLanguage>();

    auto scriptingServer = engine.findSubsystem<PhScriptingServer>();

    if (!scriptingServer)
      return false;

    scriptingServer->registerLanguage(_impl->language);

    _impl->initialized = true;
    return true;

  } catch (const std::exception &) {
    return false;
  }
}

void PhPythonPlugin::finalize() {
  if (!_impl->initialized)
    return;

  if (_impl->language) {
    auto &engine = PhEngine::getInstance();
    auto scriptingServer = engine.findSubsystem<PhScriptingServer>();

    if (scriptingServer)
      scriptingServer->unregisterLanguage(_impl->language->getName());

    _impl->language.reset();
  }

  // Before the interpreter goes: an install puts its folder on sys.path.
  if (_impl->packages) {
    if (auto *server =
            PhEngine::getInstance().findSubsystem<PhScriptPackageServer>())
      server->removeBackend(_impl->packages->language());
    _impl->packages.reset();
  }
  PhPythonBindings::finalize();

  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhPythonPlugin>("PythonPlugin")
      .module("Python")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhPythonPlugin::initialize)
      .method("finalize", &PhPythonPlugin::finalize);
}
