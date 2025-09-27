#include "PhPythonPlugin.hpp"
#include "PhPythonBindings.hpp"
#include "PhPythonLanguage.hpp"
#include "PhReflection.hpp"
#include <PhEngine.hpp>
#include <PhScriptingServer.hpp>
#include <iostream>
#include <memory>

struct PhPythonPlugin::Impl {
  std::shared_ptr<PhPythonLanguage> language;
  bool initialized = false;
};

// --- Constructor & Destructor ---
PhPythonPlugin::PhPythonPlugin() : _impl(std::make_unique<Impl>()) {}

PhPythonPlugin::~PhPythonPlugin() = default;

// --- Interface Implementation ---
bool PhPythonPlugin::initialize() {
  if (_impl->initialized) {
    std::cerr << "[PhPythonPlugin] Already initialized" << std::endl;
    return false;
  }

  std::cout << "[PhPythonPlugin] Initializing..." << std::endl;

  try {
    PhPythonBindings::initialize();

    // Create Python language instance
    _impl->language = std::make_shared<PhPythonLanguage>();

    // Get ScriptingServer from Engine
    auto &engine = PhEngine::getInstance();
    auto scriptingServer = engine.getServer<PhScriptingServer>();

    if (scriptingServer) {
      scriptingServer->registerLanguage(_impl->language);
      std::cout
          << "[PhPythonPlugin] Registered Python language with ScriptingServer"
          << std::endl;
    } else {
      std::cerr << "[PhPythonPlugin] ScriptingServer not found in Engine"
                << std::endl;
      return false;
    }

    _impl->initialized = true;
    std::cout << "[PhPythonPlugin] Initialization complete" << std::endl;
    return true;

  } catch (const std::exception &e) {
    std::cerr << "[PhPythonPlugin] Initialization failed: " << e.what()
              << std::endl;
    return false;
  }
}

void PhPythonPlugin::finalize() {
  if (!_impl->initialized) {
    return;
  }

  std::cout << "[PhPythonPlugin] Finalizing..." << std::endl;

  // Unregister language from ScriptingServer
  if (_impl->language) {
    auto &engine = PhEngine::getInstance();
    auto scriptingServer = engine.getServer<PhScriptingServer>();

    if (scriptingServer) {
      scriptingServer->unregisterLanguage(_impl->language->getName());
      std::cout << "[PhPythonPlugin] Unregistered Python language" << std::endl;
    }

    _impl->language.reset();
  }

  PhPythonBindings::finalize();

  _impl->initialized = false;
  std::cout << "[PhPythonPlugin] Finalization complete" << std::endl;
}

// --- Registration ---
PH_REGISTRATION {
  PhType<PhPythonPlugin>("PhPythonPlugin")
      .constructor<>()
      .base_class<PhPluginInterface>()
      .base_class<PhObject>()
      .method("initialize", &PhPythonPlugin::initialize)
      .method("finalize", &PhPythonPlugin::finalize);
}
