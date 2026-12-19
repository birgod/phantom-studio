#include "PhJoltPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhJoltProvider.hpp"

struct PhJoltPlugin::Impl {
  bool initialized = false;
};

PhJoltPlugin::PhJoltPlugin() : _impl(std::make_unique<Impl>()) {}

PhJoltPlugin::~PhJoltPlugin() = default;

bool PhJoltPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhJoltProvider>());
  _impl->initialized = true;
  return true;
}

void PhJoltPlugin::finalize() {
  if (!_impl->initialized)
    return;
  _impl->initialized = false;
}
