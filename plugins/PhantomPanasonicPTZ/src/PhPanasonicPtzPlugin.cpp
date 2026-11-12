#include "PhPanasonicPtzPlugin.hpp"
#include "PhPanasonicPtzResource.hpp"
#include <PhReflection.hpp>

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
  // Their threads run this module's code, which is unmapped next.
  PhPtzCameraResource::stopAll([](PhPtzCameraResource &camera) {
    return dynamic_cast<PhPanasonicPtzResource *>(&camera) != nullptr;
  });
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
