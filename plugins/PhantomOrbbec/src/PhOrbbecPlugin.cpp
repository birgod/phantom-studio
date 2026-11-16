#include "PhOrbbecPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhOrbbecDeviceResource.hpp"

bool PhOrbbecPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to register by hand: the device resource is a reflected type, so
  // the asset browser offers it and the engine's sensor consumers take it as
  // soon as this module is loaded. The SDK starts when a camera is wanted.
  _initialized = true;
  return true;
}

void PhOrbbecPlugin::finalize() {
  if (!_initialized)
    return;
  // The SDK's threads (enumeration, the IMU, playback) run code that is
  // unmapped right after. The cameras the engine has stopped already.
  PhOrbbecDeviceResource::shutdown();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhOrbbecPlugin>("OrbbecPlugin")
      .module("Orbbec")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhOrbbecPlugin::initialize)
      .method("finalize", &PhOrbbecPlugin::finalize);
}
