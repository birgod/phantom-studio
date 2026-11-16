#include "PhAxisPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhAxisCameraResource.hpp"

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
  // The cameras' threads are stopped by the plugin server before this.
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
