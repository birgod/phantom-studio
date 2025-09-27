#include "PhEngine.hpp"
#include "PhGraphicsServer.hpp"
#include "PhServerInterface.hpp"
#include "core/PhReflection.hpp"
#include "plugin/PhPluginServer.hpp"
#include "resource/PhResourceServer.hpp"
#include "scripting/PhScriptingServer.hpp"
#include <algorithm>
#include <iostream>
#include <unordered_map>
#include <vector>

struct PhEngine::Impl {
  std::unordered_map<std::type_index, std::unique_ptr<PhServerInterface>>
      servers;
  bool initialized = false;

  // Server initialization order (for dependency management)
  std::vector<std::type_index> initializationOrder;

  // Helper methods
  void setupInitializationOrder() {
    // Define initialization order if needed
    // For example: ResourceServer -> GraphicsServer -> ScriptingServer ->
    // PluginServer
    initializationOrder.clear();
    initializationOrder.reserve(servers.size());

    // Add servers in preferred order if they exist
    auto addIfExists = [this](const std::type_index &idx) {
      if (servers.find(idx) != servers.end()) {
        initializationOrder.push_back(idx);
      }
    };

    // Define explicit order for known servers
    addIfExists(std::type_index(typeid(PhResourceServer)));
    addIfExists(std::type_index(typeid(PhGraphicsServer)));
    addIfExists(std::type_index(typeid(PhScriptingServer)));
    addIfExists(std::type_index(typeid(PhPluginServer)));

    // Add any remaining servers not in explicit order
    for (const auto &[typeIdx, server] : servers) {
      if (std::find(initializationOrder.begin(), initializationOrder.end(),
                    typeIdx) == initializationOrder.end()) {
        initializationOrder.push_back(typeIdx);
      }
    }
  }
};

// --- Singleton Instance ---
PhEngine &PhEngine::getInstance() {
  static PhEngine instance;
  return instance;
}

// --- Constructor & Destructor ---
PhEngine::PhEngine() : _impl(std::make_unique<Impl>()) {}

PhEngine::~PhEngine() { finalize(); }

// --- Initialization ---
bool PhEngine::initialize() {
  if (_impl->initialized) {
    std::cerr << "PhEngine already initialized." << std::endl;
    return false;
  }

  std::cout << "PhEngine Initializing..." << std::endl;

  // --- 1. Register all core engine servers ---
  std::cout << "Registering core servers..." << std::endl;
  registerServer(std::make_unique<PhGraphicsServer>());
  registerServer(std::make_unique<PhResourceServer>());
  registerServer(std::make_unique<PhScriptingServer>());
  registerServer(std::make_unique<PhPluginServer>());
  std::cout << "Core servers registered." << std::endl;

  // --- 2. Setup initialization order ---
  _impl->setupInitializationOrder();

  // --- 3. Initialize all registered servers in order ---
  std::cout << "Initializing all registered servers..." << std::endl;
  for (const auto &typeIdx : _impl->initializationOrder) {
    auto &server = _impl->servers[typeIdx];
    std::cout << "  -> Initializing " << typeIdx.name() << std::endl;
    if (!server->initialize()) {
      std::cerr << "  -> FAILED to initialize " << typeIdx.name() << std::endl;
      // Cleanup already initialized servers
      finalize();
      return false;
    }
  }

  // --- 4. Load all plugins from the 'plugins' directory ---
  std::cout << "Loading all plugins..." << std::endl;
  if (auto pluginServer = getServer<PhPluginServer>()) {
    // The executable is in 'bin', plugins are in 'bin/plugins'.
    // The relative path from the executable's location is "./plugins".
    pluginServer->loadPluginsFromDirectory("./plugins");
  } else {
    std::cerr << "PhPluginServer not found. Cannot load plugins." << std::endl;
  }

  _impl->initialized = true;
  std::cout << "PhEngine Initialized Successfully." << std::endl;
  return true;
}

void PhEngine::finalize() {
  if (!_impl || !_impl->initialized) {
    return;
  }

  std::cout << "PhEngine Finalizing..." << std::endl;

  // Finalize in reverse order of initialization
  for (auto it = _impl->initializationOrder.rbegin();
       it != _impl->initializationOrder.rend(); ++it) {
    auto serverIt = _impl->servers.find(*it);
    if (serverIt != _impl->servers.end()) {
      std::cout << "  -> Finalizing " << it->name() << std::endl;
      serverIt->second->finalize();
    }
  }

  _impl->servers.clear();
  _impl->initializationOrder.clear();
  _impl->initialized = false;
  std::cout << "All servers finalized." << std::endl;
}

// --- Server Management ---
void PhEngine::registerServerInternal(
    std::type_index typeIdx, std::unique_ptr<PhServerInterface> server) {
  if (!_impl) {
    return;
  }

  if (_impl->initialized) {
    std::cerr << "Cannot register servers after engine initialization."
              << std::endl;
    return;
  }

  _impl->servers[typeIdx] = std::move(server);
}

PhServerInterface *PhEngine::getServerInternal(std::type_index typeIdx) const {
  if (!_impl) {
    return nullptr;
  }

  auto it = _impl->servers.find(typeIdx);
  if (it != _impl->servers.end()) {
    return it->second.get();
  }
  return nullptr;
}

// --- Engine State ---
bool PhEngine::isInitialized() const { return _impl && _impl->initialized; }

size_t PhEngine::getServerCount() const {
  return _impl ? _impl->servers.size() : 0;
}

// --- Registration ---
PH_REGISTRATION {
  PhType<PhEngine>("PhEngine")
      .singleton_instance(&PhEngine::getInstance)
      .method("initialize", &PhEngine::initialize)
      .method("finalize", &PhEngine::finalize)
      .method("isInitialized", &PhEngine::isInitialized)
      .method("getServerCount", &PhEngine::getServerCount)
      .metadata("version", 1.0)
      .metadata("description", "Core engine singleton");
}
