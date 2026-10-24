#include "PhAiServer.hpp"
#include "PhAiProvider.hpp"
#include "PhReflection.hpp"
#include <mutex>
#include <thread>
#include <unordered_map>

struct PhAiServer::Impl {
  std::unordered_map<std::string, std::shared_ptr<PhAiProvider>> providers;
  std::vector<std::string> providerOrder;
  std::string defaultProvider;
  bool initialized = false;

  struct Models {
    bool known = false;
    std::vector<std::string> names;
    std::vector<std::function<void()>> waiting;
    std::thread asking;
  };
  mutable std::mutex modelsMutex;
  mutable std::unordered_map<std::string, Models> models;

  // The provider's code runs on these threads, so a provider is not let go
  // while one is still asking it.
  // Waits for the question to be answered, then forgets the answer.
  void stopAsking(const std::string &name) {
    std::thread asking;
    {
      std::lock_guard lock(modelsMutex);
      auto it = models.find(name);
      if (it == models.end())
        return;
      asking = std::move(it->second.asking);
    }
    if (asking.joinable())
      asking.join();
    std::lock_guard lock(modelsMutex);
    // Someone may have asked again meanwhile; that question stays.
    if (auto it = models.find(name);
        it != models.end() && !it->second.asking.joinable())
      models.erase(it);
  }

  ~Impl() {
    for (auto &[name, entry] : models)
      if (entry.asking.joinable())
        entry.asking.join();
  }
};

PhAiServer::PhAiServer() : _impl(std::make_unique<Impl>()) {}

PhAiServer::~PhAiServer() = default;

bool PhAiServer::initialize() {
  if (_impl->initialized)
    return false;
  _impl->initialized = true;
  return true;
}

void PhAiServer::finalize() {
  if (!_impl->initialized)
    return;
  std::vector<std::string> asked;
  {
    std::lock_guard lock(_impl->modelsMutex);
    for (const auto &[name, models] : _impl->models)
      asked.push_back(name);
  }
  for (const auto &name : asked)
    _impl->stopAsking(name);
  _impl->providers.clear();
  _impl->providerOrder.clear();
  _impl->defaultProvider.clear();
  _impl->initialized = false;
}

void PhAiServer::registerProvider(
    const std::shared_ptr<PhAiProvider> &provider) {
  if (!provider)
    return;
  const std::string name = provider->name();
  if (name.empty() || _impl->providers.contains(name))
    return;
  _impl->providers[name] = provider;
  _impl->providerOrder.push_back(name);
  if (_impl->defaultProvider.empty())
    _impl->defaultProvider = name;
}

void PhAiServer::unregisterProvider(const std::string &name) {
  _impl->stopAsking(name);
  _impl->providers.erase(name);
  std::erase(_impl->providerOrder, name);
  if (_impl->defaultProvider == name)
    _impl->defaultProvider =
        _impl->providerOrder.empty() ? std::string() : _impl->providerOrder[0];
}

bool PhAiServer::hasProvider(const std::string &name) const {
  return _impl->providers.contains(name);
}

PhAiProvider *PhAiServer::getProvider(const std::string &name) const {
  auto it = _impl->providers.find(name);
  return it == _impl->providers.end() ? nullptr : it->second.get();
}

std::vector<std::string> PhAiServer::getProviderNames() const {
  std::vector<std::string> names;
  names.reserve(_impl->providers.size());
  for (const auto &name : _impl->providerOrder)
    if (_impl->providers.contains(name))
      names.push_back(name);
  return names;
}

std::vector<std::string>
PhAiServer::knownModelNames(const std::string &name,
                            std::function<void()> whenKnown) const {
  auto it = _impl->providers.find(name);
  if (it == _impl->providers.end())
    return {};
  if (it->second->modelsAreLocal())
    return it->second->modelNames();
  std::lock_guard lock(_impl->modelsMutex);
  auto &models = _impl->models[name];
  if (models.known)
    return models.names;
  if (whenKnown)
    models.waiting.push_back(std::move(whenKnown));
  if (!models.asking.joinable())
    models.asking =
        std::thread([impl = _impl.get(), name, provider = it->second] {
          std::vector<std::string> names = provider->modelNames();
          std::vector<std::function<void()>> waiting;
          {
            std::lock_guard lock(impl->modelsMutex);
            auto &models = impl->models[name];
            models.known = true;
            models.names = std::move(names);
            waiting = std::move(models.waiting);
          }
          for (const auto &callback : waiting)
            callback();
        });
  return {};
}

void PhAiServer::forgetModelNames(const std::string &name) {
  _impl->stopAsking(name);
}

void PhAiServer::setDefaultProvider(const std::string &name) {
  if (_impl->providers.contains(name))
    _impl->defaultProvider = name;
}

PhAiProvider *PhAiServer::getDefaultProvider(PhAiNeed need) const {
  if (auto *chosen = getProvider(_impl->defaultProvider);
      chosen && chosen->can(need))
    return chosen;
  for (const auto &name : _impl->providerOrder)
    if (auto *provider = getProvider(name); provider && provider->can(need))
      return provider;
  return nullptr;
}

PhAiProvider *PhAiServer::resolveProvider(const std::string &name,
                                          PhAiNeed need) const {
  return name.empty() ? getDefaultProvider(need) : getProvider(name);
}

PH_REGISTRATION {
  PhType<PhAiServer>("AiServer")
      .module("AI")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("hasProvider", &PhAiServer::hasProvider)
      .params({"name"})
      .method("getProviderNames", &PhAiServer::getProviderNames)
      .method("unregisterProvider", &PhAiServer::unregisterProvider)
      .params({"name"})
      .meta(PhMeta::Internal, true)
      .method("setDefaultProvider", &PhAiServer::setDefaultProvider)
      .params({"name"});
}
