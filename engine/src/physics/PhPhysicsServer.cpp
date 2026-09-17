#include "PhPhysicsServer.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <unordered_map>

struct PhPhysicsServer::Impl {
  std::unordered_map<std::string, std::shared_ptr<PhPhysicsProvider>> providers;
  std::vector<std::string> providerOrder;
  std::string defaultProvider;
  bool initialized = false;
};

PhPhysicsServer::PhPhysicsServer() : _impl(std::make_unique<Impl>()) {}

PhPhysicsServer::~PhPhysicsServer() = default;

bool PhPhysicsServer::initialize() {
  if (_impl->initialized)
    return false;
  _impl->initialized = true;
  return true;
}

void PhPhysicsServer::finalize() {
  if (!_impl->initialized)
    return;
  _impl->providers.clear();
  _impl->providerOrder.clear();
  _impl->defaultProvider.clear();
  _impl->initialized = false;
}

void PhPhysicsServer::registerProvider(
    const std::shared_ptr<PhPhysicsProvider> &provider) {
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

void PhPhysicsServer::unregisterProvider(const std::string &name) {
  _impl->providers.erase(name);
  std::erase(_impl->providerOrder, name);
  if (_impl->defaultProvider == name)
    _impl->defaultProvider =
        _impl->providerOrder.empty() ? std::string() : _impl->providerOrder[0];
}

bool PhPhysicsServer::hasProvider(const std::string &name) const {
  return _impl->providers.contains(name);
}

PhPhysicsProvider *PhPhysicsServer::getProvider(const std::string &name) const {
  auto it = _impl->providers.find(name);
  return it == _impl->providers.end() ? nullptr : it->second.get();
}

std::vector<std::string> PhPhysicsServer::getProviderNames() const {
  std::vector<std::string> names;
  names.reserve(_impl->providers.size());
  for (const auto &name : _impl->providerOrder)
    if (_impl->providers.contains(name))
      names.push_back(name);
  return names;
}

void PhPhysicsServer::setDefaultProvider(const std::string &name) {
  if (_impl->providers.contains(name))
    _impl->defaultProvider = name;
}

PhPhysicsProvider *PhPhysicsServer::getDefaultProvider() const {
  return getProvider(_impl->defaultProvider);
}

std::vector<PhPhysicsProviderInfo> PhPhysicsServer::getProviders() const {
  std::vector<PhPhysicsProviderInfo> providers;
  for (const auto &name : getProviderNames()) {
    const PhPhysicsProvider *provider = getProvider(name);
    if (!provider)
      continue;
    PhPhysicsProviderInfo info{.name = name,
                               .isDefault = name == _impl->defaultProvider};
    // Every flag the backend declares, so a feature added to the enum is
    // reported the day a backend claims it.
    const uint32_t features = provider->capabilities().features;
    for (uint32_t bit = 0; bit < 32; ++bit)
      if (features & (1u << bit))
        info.features.push_back(
            phPhysicsFeatureName(static_cast<PhPhysicsFeature>(1u << bit)));
    providers.push_back(std::move(info));
  }
  return providers;
}

PH_REGISTRATION {
  PhType<PhPhysicsProviderInfo>("PhysicsProviderInfo")
      .module("Physics")
      .constructor<>()
      .property("name", &PhPhysicsProviderInfo::name)
      .property("features", &PhPhysicsProviderInfo::features)
      .property("isDefault", &PhPhysicsProviderInfo::isDefault);

  PhType<PhPhysicsServer>("PhysicsServer")
      .module("Physics")
      .constructor<>()
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("initialize", &PhPhysicsServer::initialize)
      .method("finalize", &PhPhysicsServer::finalize)
      .method("hasProvider", &PhPhysicsServer::hasProvider)
      .meta(PhMeta::ReadOnly, true)
      .method("getProviderNames", &PhPhysicsServer::getProviderNames)
      .meta(PhMeta::ReadOnly, true)
      .method("getProviders", &PhPhysicsServer::getProviders)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "Every physics backend and what it can simulate. Check before "
            "choosing one for a scene: a model built on joints or tendons "
            "only behaves correctly on a backend that supports them.")
      .method("setDefaultProvider", &PhPhysicsServer::setDefaultProvider);
}
