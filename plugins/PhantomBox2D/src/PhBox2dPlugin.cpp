#include "PhBox2dPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhBox2dWorld.hpp"

struct PhBox2dPlugin::Impl {
  bool initialized = false;
};

PhBox2dPlugin::PhBox2dPlugin() : _impl(std::make_unique<Impl>()) {}

PhBox2dPlugin::~PhBox2dPlugin() = default;

bool PhBox2dPlugin::initialize() {
  if (_impl->initialized)
    return false;
  phBox2dRouteMessages();
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhBox2dProvider>());
  _impl->initialized = true;
  return true;
}

// ⚠️ The worlds are this module's code: the server destroys every one it made
// before this returns, and the scenes holding them are left with nothing.
void PhBox2dPlugin::finalize() {
  if (!_impl->initialized)
    return;
  _impl->initialized = false;
}
