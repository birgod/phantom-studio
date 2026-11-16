#include "PhBox2dPlugin.hpp"

#include <PhEngine.hpp>
#include <physics/PhPhysicsServer.hpp>
#include <reflection/PhReflection.hpp>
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
  if (auto *server = PhEngine::getInstance().findSubsystem<PhPhysicsServer>())
    server->register2dProvider(std::make_shared<PhBox2dProvider>());
  _impl->initialized = true;
  return true;
}

// ⚠️ The worlds are this module's code: the server destroys every one it made
// before this returns, and the scenes holding them are left with nothing.
void PhBox2dPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhPhysicsServer>())
    server->unregister2dProvider(PhBox2dProvider::kName);
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhBox2dPlugin>("Box2dPlugin")
      .module("Box2D")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhBox2dPlugin::initialize)
      .method("finalize", &PhBox2dPlugin::finalize);
}
