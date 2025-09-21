#include "PhEngine.hpp"
#include "PhGraphicsServer.hpp" // Include concrete servers to be registered
#include "resource/PhResourceServer.hpp"
#include "plugin/PhPluginServer.hpp"
#include <iostream>

PhEngine::~PhEngine() { finalize(); }

bool PhEngine::initialize() {
  std::cout << "PhEngine Initializing..." << std::endl;

  // --- 1. Register all core engine servers directly here ---
  std::cout << "Registering core servers..." << std::endl;
  registerServer(std::make_unique<PhGraphicsServer>());
  registerServer(std::make_unique<PhResourceServer>());
  registerServer(std::make_unique<PhPluginServer>());
  // registerServer(std::make_unique<PhAudioServer>());
  // registerServer(std::make_unique<PhPhysicsServer>());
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

PH_REGISTER_SINGLETON_CLASS(PhEngine)
