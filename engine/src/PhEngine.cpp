#include "PhEngine.hpp"
#include "PhAssetServer.hpp"
#include "PhConfigBackend.hpp"
#include "PhFile.hpp"
#include "PhFilePath.hpp"
#include "PhGraphicsServer.hpp"
#include "PhImageCodecRegistry.hpp"
#include "PhSceneContainer3dCodecRegistry.hpp"
#include "PhPluginServer.hpp"
#include "PhProjectConfig.hpp"
#include "PhReflection.hpp"
#include "PhResourceServer.hpp"
#include "PhSceneServer.hpp"
#include "PhScriptingServer.hpp"
#include "PhServerInterface.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

struct PhEngine::Impl {
  std::unordered_map<std::type_index, std::unique_ptr<PhServerInterface>>
      servers;
  bool initialized = false;

  // Project state (populated by load())
  std::string projectRoot;
  PhProjectConfig projectConfig;
  PhEngineConfig engineConfig;
  PhPluginConfig pluginConfig;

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
    addIfExists(std::type_index(typeid(PhImageCodecRegistry)));
    addIfExists(std::type_index(typeid(PhSceneContainer3dCodecRegistry)));
    addIfExists(std::type_index(typeid(PhGraphicsServer)));
    addIfExists(std::type_index(typeid(PhResourceServer)));
    addIfExists(std::type_index(typeid(PhAssetServer)));
    addIfExists(std::type_index(typeid(PhSceneServer)));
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

bool PhEngine::initialize() {
  if (_impl->initialized) {
    std::cerr << "PhEngine already initialized." << std::endl;
    return false;
  }

  std::cout << "PhEngine Initializing..." << std::endl;

  std::cout << "Registering core servers..." << std::endl;
  registerServer(std::make_unique<PhImageCodecRegistry>());
  registerServer(std::make_unique<PhSceneContainer3dCodecRegistry>());
  registerServer(std::make_unique<PhGraphicsServer>());
  registerServer(std::make_unique<PhResourceServer>());
  registerServer(std::make_unique<PhAssetServer>());
  registerServer(std::make_unique<PhSceneServer>());
  registerServer(std::make_unique<PhScriptingServer>());
  registerServer(std::make_unique<PhPluginServer>());
  std::cout << "Core servers registered." << std::endl;

  std::cout << "Loading and initializing all plugins..." << std::endl;
  if (auto pluginServer = getServer<PhPluginServer>()) {
    pluginServer->loadPluginsFromDirectory("./plugins");
  } else {
    std::cerr << "PhPluginServer not found." << std::endl;
    return false;
  }

  _impl->setupInitializationOrder();

  std::cout << "Initializing all servers..." << std::endl;
  for (const auto &typeIdx : _impl->initializationOrder) {
    auto &server = _impl->servers[typeIdx];
    std::cout << "  -> Initializing " << typeIdx.name() << std::endl;
    if (!server->initialize()) {
      std::cerr << "  -> FAILED to initialize " << typeIdx.name() << std::endl;
      finalize();
      return false;
    }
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

// --- Project load / save ---

bool PhEngine::load(const std::string &phantomTomlPath) {
  const fs::path projectDir =
      fs::absolute(PhFile::resolvePath(phantomTomlPath)).parent_path();
  PhFilePath::setProjectRoot(projectDir);

  PhProjectConfig projCfg;
  if (!PhConfigBackend::loadProject(projCfg, phantomTomlPath)) {
    std::cerr << "PhEngine::load: failed to read " << phantomTomlPath
              << std::endl;
    return false;
  }

  PhEngineConfig engCfg;
  const std::string enginePath = "project://" + projCfg.config.engine;
  PhConfigBackend::loadEngine(engCfg, enginePath); // missing file → defaults

  PhPluginConfig plugCfg;
  const std::string pluginPath = "project://" + projCfg.config.plugins;
  PhConfigBackend::loadPlugin(plugCfg, pluginPath); // missing file → defaults

  // Apply to servers
  if (auto *rs = getServer<PhResourceServer>()) {
    const std::string resRoot = (projectDir / projCfg.paths.assets).string();
    rs->setProjectRoot(resRoot);
  }

  // Store resolved state
  _impl->projectRoot = projectDir.string();
  _impl->projectConfig = projCfg;
  _impl->engineConfig = engCfg;
  _impl->pluginConfig = plugCfg;

  return true;
}

bool PhEngine::save(const std::string &phantomTomlPath) const {
  const fs::path projectDir =
      fs::absolute(PhFile::resolvePath(phantomTomlPath)).parent_path();
  PhFilePath::setProjectRoot(projectDir);

  if (!PhConfigBackend::saveProject(_impl->projectConfig, phantomTomlPath))
    return false;

  const std::string enginePath =
      "project://" + _impl->projectConfig.config.engine;
  if (!PhConfigBackend::saveEngine(_impl->engineConfig, enginePath))
    return false;

  const std::string pluginPath =
      "project://" + _impl->projectConfig.config.plugins;
  if (!PhConfigBackend::savePlugin(_impl->pluginConfig, pluginPath))
    return false;

  return true;
}

std::string PhEngine::getProjectRoot() const {
  return _impl ? _impl->projectRoot : std::string{};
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
