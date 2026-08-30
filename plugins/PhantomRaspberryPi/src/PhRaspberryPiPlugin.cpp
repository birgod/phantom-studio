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
  // Every registered provider stays live, so this header joins whatever else
  // is attached (a USB cable, the desktop mock) and a node names the one it
  // drives -- "raspberrypi:header" here.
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
  PhType<PhRaspberryPiPlugin>("RaspberryPiPlugin").module("RaspberryPi")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhRaspberryPiPlugin::initialize)
      .method("finalize", &PhRaspberryPiPlugin::finalize);
}
