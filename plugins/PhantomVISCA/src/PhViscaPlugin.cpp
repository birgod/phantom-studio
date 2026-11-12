#include "PhViscaPlugin.hpp"
#include "PhViscaCameraResource.hpp"
#include <PhReflection.hpp>

bool PhViscaPlugin::initialize() {
  if (_initialized)
    return false;
  // The camera is a reflected device type: "New Asset" offers it as soon as
  // this module is loaded.
  _initialized = true;
  return true;
}

void PhViscaPlugin::finalize() {
  if (!_initialized)
    return;
  // Their threads run this module's code, which is unmapped next.
  PhPtzCameraResource::stopAll([](PhPtzCameraResource &camera) {
    return dynamic_cast<PhViscaCameraResource *>(&camera) != nullptr;
  });
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhViscaPlugin>("ViscaPlugin")
      .module("VISCA")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhViscaPlugin::initialize)
      .method("finalize", &PhViscaPlugin::finalize);
}
