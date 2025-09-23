#include "PhEngine.hpp"
#include "PhGraphicsServer.hpp"
#include "core/PhReflection.hpp"
#include "plugin/PhPluginServer.hpp"
#include "resource/PhResourceServer.hpp"
#include "scripting/PhScriptingServer.hpp"
#include <iostream>

PH_REGISTRATION {
  PhType<PhEngine>("PhEngine")
      .singleton_instance(&PhEngine::getInstance)
      .method("initialize", &PhEngine::initialize)
      .method("finalize", &PhEngine::finalize)
      .metadata("version", 1.0)
      .metadata("description", "Core engine singleton");
}

PhEngine::~PhEngine() { finalize(); }

bool PhEngine::initialize() {
  std::cout << "PhEngine Initializing..." << std::endl;

  // --- 1. Register all core engine servers ---
  std::cout << "Registering core servers..." << std::endl;
  registerServer(std::make_unique<PhGraphicsServer>());
  registerServer(std::make_unique<PhResourceServer>());
  registerServer(std::make_unique<PhScriptingServer>());
  registerServer(std::make_unique<PhPluginServer>());
  std::cout << "Core servers registered." << std::endl;

  // --- 2. Initialize all registered servers ---
  std::cout << "Initializing all registered servers..." << std::endl;
  for (auto const &[type_idx, server] : _servers) {
    std::cout << "  -> Initializing " << type_idx.name() << std::endl;
    if (!server->initialize()) {
      std::cerr << "  -> FAILED to initialize " << type_idx.name() << std::endl;
      return false;
    }
  }

  // --- 3. Load all plugins from the 'plugins' directory ---
  std::cout << "Loading all plugins..." << std::endl;
  if (auto pluginServer = getServer<PhPluginServer>()) {
    // The executable is in 'bin', plugins are in 'bin/plugins'.
    // The relative path from the executable's location is "./plugins".
    pluginServer->loadPluginsFromDirectory("./plugins");
  } else {
    std::cerr << "PhPluginServer not found. Cannot load plugins." << std::endl;
  }

  std::cout << "PhEngine Initialized Successfully." << std::endl;
  return true;
}

void PhEngine::finalize() {
  std::cout << "PhEngine Finalizing..." << std::endl;
  for (auto const &[type_idx, server] : _servers) {
    std::cout << "  -> Finalizing " << type_idx.name() << std::endl;
    server->finalize();
  }
  _servers.clear();
  std::cout << "All servers finalized." << std::endl;
}
