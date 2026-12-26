#include "PhOpenCodePlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhOpenCodeProvider.hpp"

struct PhOpenCodePlugin::Impl {
  bool initialized = false;
};

PhOpenCodePlugin::PhOpenCodePlugin() : _impl(std::make_unique<Impl>()) {}

PhOpenCodePlugin::~PhOpenCodePlugin() = default;

bool PhOpenCodePlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhOpenCodeProvider>());
  _impl->initialized = true;
  return true;
}

void PhOpenCodePlugin::finalize() { _impl->initialized = false; }
