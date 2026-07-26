#include "PhJoltPlugin.hpp"
#include "PhJoltProvider.hpp"
#include <PhEngine.hpp>
#include <PhPhysicsServer.hpp>
#include <PhReflection.hpp>

struct PhJoltPlugin::Impl {
  bool initialized = false;
};

PhJoltPlugin::PhJoltPlugin() : _impl(std::make_unique<Impl>()) {}

PhJoltPlugin::~PhJoltPlugin() = default;

bool PhJoltPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhPhysicsServer>())
    server->registerProvider(std::make_shared<PhJoltProvider>());
  _impl->initialized = true;
  return true;
}

void PhJoltPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhPhysicsServer>())
    server->unregisterProvider("jolt");
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhJoltPlugin>("PhJoltPlugin").module("Jolt")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhJoltPlugin::initialize)
      .method("finalize", &PhJoltPlugin::finalize);
}
