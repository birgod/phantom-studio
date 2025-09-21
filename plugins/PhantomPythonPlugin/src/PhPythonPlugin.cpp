#include "PhPythonPlugin.hpp"
#include "PhPythonBindings.hpp"
#include "PhPythonLanguage.hpp"
#include <PhEngine.hpp>
#include <PhScriptingServer.hpp>
#include <iostream>

PhPythonPlugin::PhPythonPlugin() {
  std::cout << "[PhPythonPlugin] Constructor" << std::endl;
}

PhPythonPlugin::~PhPythonPlugin() {
  std::cout << "[PhPythonPlugin] Destructor" << std::endl;
  // Finalize is no longer called here to prevent double finalization
  // It should be managed by the engine's plugin lifecycle.
}

bool PhPythonPlugin::initialize() {
  std::cout << "[PhPythonPlugin] Initializing..." << std::endl;

  try {
    PhPythonBindings::initialize();

    // Create Python language instance
    _launguage = std::make_shared<PhPythonLanguage>();

    // Get ScriptingServer from Engine
    auto &engine = PhEngine::getInstance();
    auto scriptingServer = engine.getServer<PhScriptingServer>();

    if (scriptingServer) {
      scriptingServer->registerLanguage(_launguage);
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

  PhPythonBindings::finalize();

  std::cout << "[PhPythonPlugin] Finalization complete" << std::endl;
}

PH_REGISTER_CLASS(PhPythonPlugin)
PH_REGISTER_PLUGIN(PhPythonPlugin)
