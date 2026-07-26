#include "PhJetsonPlugin.hpp"
#include "PhJetsonProvider.hpp"
#include <PhEngine.hpp>
#include <PhPeripheralServer.hpp>
#include <PhReflection.hpp>

struct PhJetsonPlugin::Impl {
  bool initialized = false;
};

PhJetsonPlugin::PhJetsonPlugin() : _impl(std::make_unique<Impl>()) {}

PhJetsonPlugin::~PhJetsonPlugin() = default;

bool PhJetsonPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhPeripheralServer>())
    server->registerProvider(std::make_shared<PhJetsonProvider>());
  _impl->initialized = true;
  return true;
}

void PhJetsonPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhPeripheralServer>())
    server->unregisterProvider("jetson");
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhJetsonPlugin>("PhJetsonPlugin").module("Jetson")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhJetsonPlugin::initialize)
      .method("finalize", &PhJetsonPlugin::finalize);
}
