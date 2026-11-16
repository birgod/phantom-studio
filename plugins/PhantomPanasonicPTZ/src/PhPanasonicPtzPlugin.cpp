#include "PhPanasonicPtzPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhPanasonicPtzResource.hpp"

bool PhPanasonicPtzPlugin::initialize() {
  if (_initialized)
    return false;
  // The camera is a reflected device type: "New Asset" offers it as soon as
  // this module is loaded.
  _initialized = true;
  return true;
}

void PhPanasonicPtzPlugin::finalize() {
  if (!_initialized)
    return;
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhPanasonicPtzPlugin>("PanasonicPtzPlugin")
      .module("PanasonicPTZ")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhPanasonicPtzPlugin::initialize)
      .method("finalize", &PhPanasonicPtzPlugin::finalize);
}
