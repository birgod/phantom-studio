#include "PhViscaPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhViscaCameraResource.hpp"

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
