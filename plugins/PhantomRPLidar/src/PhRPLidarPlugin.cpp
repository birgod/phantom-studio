#include "PhRPLidarPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhRPLidarResource.hpp"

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
