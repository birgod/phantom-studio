#include "PhLlamaPlugin.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiServer.hpp>
#include <core/PhProviderServer.hpp>
#include "PhLlamaProvider.hpp"

struct PhLlamaPlugin::Impl {
  bool initialized = false;
};

PhLlamaPlugin::PhLlamaPlugin() : _impl(std::make_unique<Impl>()) {}

PhLlamaPlugin::~PhLlamaPlugin() = default;

bool PhLlamaPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhLlamaProvider>());
  _impl->initialized = true;
  return true;
}

void PhLlamaPlugin::finalize() {
  if (!_impl->initialized)
    return;
  _impl->initialized = false;
}
