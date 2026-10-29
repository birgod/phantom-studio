#include "PhOusterPlugin.hpp"
#include "PhOusterLidarResource.hpp"
#include <PhReflection.hpp>

bool PhOusterPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to register by hand: the device resource is a reflected type, so
  // the asset browser offers it and the engine's sensor consumers take it as
  // soon as this module is loaded.
  _initialized = true;
  return true;
}

void PhOusterPlugin::finalize() {
  if (!_initialized)
    return;
  // The drivers' threads run this module's code, and it is unmapped right
  // after this returns.
  PhOusterLidarResource::stopAll();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhOusterPlugin>("OusterPlugin")
      .module("Ouster")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhOusterPlugin::initialize)
      .method("finalize", &PhOusterPlugin::finalize);
}
