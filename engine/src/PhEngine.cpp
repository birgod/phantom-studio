#include "PhEngine.hpp"
#include "PhGraphicsServer.hpp" // Include concrete servers to be registered
#include <iostream>

PhEngine::~PhEngine() { finalize(); }

bool PhEngine::initialize() {
  std::cout << "PhEngine Initializing..." << std::endl;

  // --- 1. Register all core engine servers directly here ---
  std::cout << "Registering core servers..." << std::endl;
  registerServer(std::make_unique<PhGraphicsServer>());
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

// --- Template method implementations ---

template <typename T> void PhEngine::registerServer(std::unique_ptr<T> server) {
  static_assert(std::is_base_of_v<PhServer, T>, "T must derive from PhServer");
  auto type_idx = std::type_index(typeid(T));
  _servers[type_idx] = std::move(server);
}

template <typename T> T *PhEngine::getServer() const {
  static_assert(std::is_base_of_v<PhServer, T>, "T must derive from PhServer");
  auto type_idx = std::type_index(typeid(T));
  auto it = _servers.find(type_idx);
  return (it != _servers.end()) ? static_cast<T *>(it->second.get()) : nullptr;
}

// --- Explicit template instantiations ---
// To avoid linker errors if implementations are in a .cpp file.
// Add a line for each server type you use with getServer<T>().
class PhGraphicsServer;
template PhGraphicsServer *PhEngine::getServer<PhGraphicsServer>() const;

PH_REGISTER_SINGLETON_CLASS(PhEngine)
