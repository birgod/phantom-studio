#include "PhBulletPlugin.hpp"

#include <PhEngine.hpp>
#include <physics/PhPhysicsServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhBulletProvider.hpp"

struct PhBulletPlugin::Impl {
  bool initialized = false;
};

PhBulletPlugin::PhBulletPlugin() : _impl(std::make_unique<Impl>()) {}

PhBulletPlugin::~PhBulletPlugin() = default;

bool PhBulletPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhPhysicsServer>())
    server->registerProvider(std::make_shared<PhBulletProvider>());
  _impl->initialized = true;
  return true;
}

void PhBulletPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhPhysicsServer>())
    server->unregisterProvider("bullet");
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhBulletPlugin>("BulletPlugin")
      .module("Bullet")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhBulletPlugin::initialize)
      .method("finalize", &PhBulletPlugin::finalize);
}
