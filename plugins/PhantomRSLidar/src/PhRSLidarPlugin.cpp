#include "PhRSLidarPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhRSLidarResource.hpp"

bool PhRSLidarPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to register by hand: the device resource is a reflected type, so
  // the asset browser offers it and the engine's sensor consumers take it as
  // soon as this module is loaded.
  _initialized = true;
  return true;
}

void PhRSLidarPlugin::finalize() {
  if (!_initialized)
    return;
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhRSLidarPlugin>("RSLidarPlugin")
      .module("RSLidar")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhRSLidarPlugin::initialize)
      .method("finalize", &PhRSLidarPlugin::finalize);
}
