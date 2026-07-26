#include "PhRaspberryPiPlugin.hpp"
#include "PhRaspberryPiProvider.hpp"
#include <PhEngine.hpp>
#include <PhPeripheralServer.hpp>
#include <PhReflection.hpp>

struct PhRaspberryPiPlugin::Impl {
  bool initialized = false;
};

PhRaspberryPiPlugin::PhRaspberryPiPlugin() : _impl(std::make_unique<Impl>()) {}

PhRaspberryPiPlugin::~PhRaspberryPiPlugin() = default;

bool PhRaspberryPiPlugin::initialize() {
  if (_impl->initialized)
    return false;
  // Registering a non-mock provider makes it the active board automatically
  // (see PhPeripheralServer::registerProvider), so graphs that ran against the
  // mock now drive real hardware unchanged.
  if (auto *server = PhEngine::getInstance().getSubsystem<PhPeripheralServer>())
    server->registerProvider(std::make_shared<PhRaspberryPiProvider>());
  _impl->initialized = true;
  return true;
}

void PhRaspberryPiPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhPeripheralServer>())
    server->unregisterProvider("raspberrypi");
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhRaspberryPiPlugin>("PhRaspberryPiPlugin").module("RaspberryPi")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhRaspberryPiPlugin::initialize)
      .method("finalize", &PhRaspberryPiPlugin::finalize);
}
