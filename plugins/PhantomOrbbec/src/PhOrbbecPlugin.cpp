#include "PhOrbbecPlugin.hpp"
#include "PhOrbbecDeviceResource.hpp"
#include <PhReflection.hpp>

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
  // The drivers' threads and the SDK's (enumeration, the IMU, playback) run
  // this module's code or the SDK's, and both are unmapped right after.
  PhOrbbecDeviceResource::stopAll();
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
