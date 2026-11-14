#include "PhAxisPlugin.hpp"
#include "PhAxisCameraResource.hpp"
#include <PhReflection.hpp>

bool PhAxisPlugin::initialize() {
  if (_initialized)
    return false;
  // The camera is a reflected device type: "New Asset" offers it as soon as
  // this module is loaded.
  _initialized = true;
  return true;
}

void PhAxisPlugin::finalize() {
  if (!_initialized)
    return;
  // Their threads run this module's code, which is unmapped next.
  PhAxisCameraResource::stopAll();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhAxisPlugin>("AxisPlugin")
      .module("AXIS")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhAxisPlugin::initialize)
      .method("finalize", &PhAxisPlugin::finalize);
}
