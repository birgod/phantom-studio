#include "PhBulletPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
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
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhBulletProvider>());
  _impl->initialized = true;
  return true;
}

void PhBulletPlugin::finalize() {
  if (!_impl->initialized)
    return;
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
