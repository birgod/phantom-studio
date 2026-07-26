#include "PhPythonPlugin.hpp"
#include "PhPythonBindings.hpp"
#include "PhPythonLanguage.hpp"
#include "PhReflection.hpp"
#include <PhEngine.hpp>
#include <PhScriptingServer.hpp>
#include <memory>

struct PhPythonPlugin::Impl {
  std::shared_ptr<PhPythonLanguage> language;
  bool initialized = false;
};

PhPythonPlugin::PhPythonPlugin() : _impl(std::make_unique<Impl>()) {}

PhPythonPlugin::~PhPythonPlugin() = default;

bool PhPythonPlugin::initialize() {
  if (_impl->initialized)
    return false;

  try {
    PhPythonBindings::initialize();

    _impl->language = std::make_shared<PhPythonLanguage>();

    auto &engine = PhEngine::getInstance();
    auto scriptingServer = engine.getSubsystem<PhScriptingServer>();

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
    auto scriptingServer = engine.getSubsystem<PhScriptingServer>();

    if (scriptingServer)
      scriptingServer->unregisterLanguage(_impl->language->getName());

    _impl->language.reset();
  }

  PhPythonBindings::finalize();

  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhPythonPlugin>("PhPythonPlugin").module("Python")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhPythonPlugin::initialize)
      .method("finalize", &PhPythonPlugin::finalize);
}
