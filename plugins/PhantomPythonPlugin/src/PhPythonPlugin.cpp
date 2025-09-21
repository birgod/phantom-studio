#include "PhPythonPlugin.hpp"
#include <PhEngine.hpp>
#include <PhScriptingServer.hpp>
#include <iostream>

PhPythonPlugin::PhPythonPlugin() {
  std::cout << "PhPythonPlugin: Constructor" << std::endl;
}

PhPythonPlugin::~PhPythonPlugin() {
  std::cout << "PhPythonPlugin: Destructor" << std::endl;
}

bool PhPythonPlugin::initialize() {
  _pythonBackend = std::make_shared<PhPythonLanguage>();

  auto scriptingServer = PhEngine::getInstance().getServer<PhScriptingServer>();

  if (scriptingServer) {
    scriptingServer->registerLanguageBackend(_pythonBackend);
  } else {
    std::cerr << "PhPythonPlugin: PhScriptingServer not found!" << std::endl;
    _pythonBackend.reset();
    return false;
  }

  std::cout << "PhPythonPlugin: Initialized." << std::endl;
  return true;
}

void PhPythonPlugin::finalize() {
  _pythonBackend.reset();
  std::cout << "PhPythonPlugin: Finalized." << std::endl;
}

PH_REGISTER_CLASS(PhPythonPlugin)
PH_REGISTER_PLUGIN(PhPythonPlugin)
