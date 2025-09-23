#include "PhPythonPlugin.hpp"
#include "PhPythonBindings.hpp"
#include "PhPythonLanguage.hpp"
#include "PhReflection.hpp"
#include <PhEngine.hpp>
#include <PhScriptingServer.hpp>
#include <iostream>

PH_REGISTRATION {
  PhType<PhPythonPlugin>("PhPythonPlugin")
      .constructor()
      .base_class<PhPluginInterface>()
      .base_class<PhObject>()
      .method("initialize", &PhPythonPlugin::initialize)
      .method("finalize", &PhPythonPlugin::finalize);
}

bool PhPythonPlugin::initialize() {
  std::cout << "[PhPythonPlugin] Initializing..." << std::endl;

  try {
    PhPythonBindings::initialize();

    // Create Python language instance
    _language = std::make_shared<PhPythonLanguage>();

    // Get ScriptingServer from Engine
    auto &engine = PhEngine::getInstance();
    auto scriptingServer = engine.getServer<PhScriptingServer>();

    if (scriptingServer) {
      scriptingServer->registerLanguage(_language);
      std::cout
          << "[PhPythonPlugin] Registered Python language with ScriptingServer"
          << std::endl;
    } else {
      std::cerr << "[PhPythonPlugin] ScriptingServer not found in Engine"
                << std::endl;
      return false;
    }

    std::cout << "[PhPythonPlugin] Initialization complete" << std::endl;
    return true;

  } catch (const std::exception &e) {
    std::cerr << "[PhPythonPlugin] Initialization failed: " << e.what()
              << std::endl;
    return false;
  }
}

void PhPythonPlugin::finalize() {
  std::cout << "[PhPythonPlugin] Finalizing..." << std::endl;

  // Unregister language from ScriptingServer
  if (_language) {
    auto &engine = PhEngine::getInstance();
    auto scriptingServer = engine.getServer<PhScriptingServer>();

    if (scriptingServer) {
      scriptingServer->unregisterLanguage(_language->getName());
      std::cout << "[PhPythonPlugin] Unregistered Python language" << std::endl;
    }

    _language.reset();
  }

  PhPythonBindings::finalize();

  std::cout << "[PhPythonPlugin] Finalization complete" << std::endl;
}
