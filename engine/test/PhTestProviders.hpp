#pragma once

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

// Providers a test adds to the engine's provider server, removed again when
// this goes so the next test finds the engine as it was. Registers a provider
// server when the engine has none (a test that does not initialize it). The
// server is looked up each time: initializing or finalizing the engine
// replaces it.
class PhTestProviders {
public:
  PhTestProviders() { server(); }
  ~PhTestProviders() {
    auto *providers = PhEngine::getInstance().findSubsystem<PhProviderServer>();
    if (!providers)
      return;
    for (auto it = _added.rbegin(); it != _added.rend(); ++it)
      providers->remove(it->first, it->second);
  }
  PhTestProviders(const PhTestProviders &) = delete;
  PhTestProviders &operator=(const PhTestProviders &) = delete;

  template <typename T> void add(std::shared_ptr<T> provider) {
    _added.emplace_back(std::string(T::kKind), provider->name());
    server().add(std::move(provider));
  }
  template <typename T> void remove(const std::string &name) {
    server().remove(T::kKind, name);
  }
  static PhProviderServer &server() {
    auto &engine = PhEngine::getInstance();
    if (!engine.findSubsystem<PhProviderServer>())
      engine.registerSubsystem(std::make_unique<PhProviderServer>());
    return engine.getSubsystem<PhProviderServer>();
  }

private:
  std::vector<std::pair<std::string, std::string>> _added;
};
