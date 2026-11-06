#include "PhRPLidarPlugin.hpp"
#include "PhRPLidarResource.hpp"
#include <PhReflection.hpp>

bool PhRPLidarPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to register by hand: the device resource is a reflected type, so
  // the asset browser offers it and the engine's sensor consumers take it as
  // soon as this module is loaded.
  _initialized = true;
  return true;
}

void PhRPLidarPlugin::finalize() {
  if (!_initialized)
    return;
  // The drivers' threads, and the SDK's under them, run this module's code,
  // and it is unmapped right after this returns.
  PhRPLidarResource::stopAll();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhRPLidarPlugin>("RPLidarPlugin")
      .module("RPLidar")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhRPLidarPlugin::initialize)
      .method("finalize", &PhRPLidarPlugin::finalize);
}
