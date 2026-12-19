#include "PhOllamaPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhOllamaProvider.hpp"

struct PhOllamaPlugin::Impl {
  bool initialized = false;
};

PhOllamaPlugin::PhOllamaPlugin() : _impl(std::make_unique<Impl>()) {}

PhOllamaPlugin::~PhOllamaPlugin() = default;

bool PhOllamaPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhOllamaProvider>());
  _impl->initialized = true;
  return true;
}

void PhOllamaPlugin::finalize() { _impl->initialized = false; }
