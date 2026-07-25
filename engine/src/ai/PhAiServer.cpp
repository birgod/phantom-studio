#include "PhAiServer.hpp"
#include "PhAiProvider.hpp"
#include "PhReflection.hpp"
#include <unordered_map>

struct PhAiServer::Impl {
  std::unordered_map<std::string, std::shared_ptr<PhAiProvider>> providers;
  std::vector<std::string> providerOrder;
  std::string defaultProvider;
  bool initialized = false;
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
PhAiServer::getProviderNames(PhAiProvider::Kind kind) const {
  std::vector<std::string> names;
  for (const auto &name : _impl->providerOrder) {
    auto it = _impl->providers.find(name);
    if (it != _impl->providers.end() && it->second->kind() == kind)
      names.push_back(name);
  }
  return names;
}

void PhAiServer::setDefaultProvider(const std::string &name) {
  if (_impl->providers.contains(name))
    _impl->defaultProvider = name;
}

PhAiProvider *PhAiServer::getDefaultProvider() const {
  return getProvider(_impl->defaultProvider);
}

PH_REGISTRATION {
  PhType<PhAiServer>("PhAiServer")
      .module("Phantom.AI")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("hasProvider", &PhAiServer::hasProvider)
      .parameter_names({"name"})
      .method("getProviderNames",
              static_cast<std::vector<std::string> (PhAiServer::*)() const>(
                  &PhAiServer::getProviderNames))
      .method("unregisterProvider", &PhAiServer::unregisterProvider)
      .parameter_names({"name"})
      .method("setDefaultProvider", &PhAiServer::setDefaultProvider)
      .parameter_names({"name"});
}
