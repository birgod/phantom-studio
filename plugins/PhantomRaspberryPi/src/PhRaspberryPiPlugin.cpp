#include "PhRaspberryPiPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhRaspberryPiHeaderResource.hpp"

struct PhRaspberryPiPlugin::Impl {
  bool initialized = false;
};

PhRaspberryPiPlugin::PhRaspberryPiPlugin() : _impl(std::make_unique<Impl>()) {}

PhRaspberryPiPlugin::~PhRaspberryPiPlugin() = default;

bool PhRaspberryPiPlugin::initialize() {
  if (_impl->initialized)
    return false;
  // Nothing to register: the header is a device asset
  // (RaspberryPiHeaderResource), which reflection already offers.
  _impl->initialized = true;
  return true;
}

void PhRaspberryPiPlugin::finalize() {
  if (!_impl->initialized)
    return;
  // The open lines are this module's objects, and it is unmapped right after.
  PhPinHeaderResource::closeAll([](PhPinHeaderResource &header) {
    return dynamic_cast<PhRaspberryPiHeaderResource *>(&header) != nullptr;
  });
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhRaspberryPiPlugin>("RaspberryPiPlugin")
      .module("RaspberryPi")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhRaspberryPiPlugin::initialize)
      .method("finalize", &PhRaspberryPiPlugin::finalize);
}
