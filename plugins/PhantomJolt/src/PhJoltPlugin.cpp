#include "PhJoltPlugin.hpp"

#include <PhEngine.hpp>
#include <physics/PhPhysicsServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhJoltProvider.hpp"

struct PhJoltPlugin::Impl {
  bool initialized = false;
};

PhJoltPlugin::PhJoltPlugin() : _impl(std::make_unique<Impl>()) {}

PhJoltPlugin::~PhJoltPlugin() = default;

bool PhJoltPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhPhysicsServer>())
    server->registerProvider(std::make_shared<PhJoltProvider>());
  _impl->initialized = true;
  return true;
}

void PhJoltPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhPhysicsServer>())
    server->unregisterProvider("jolt");
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhJoltPlugin>("JoltPlugin")
      .module("Jolt")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhJoltPlugin::initialize)
      .method("finalize", &PhJoltPlugin::finalize);
}
