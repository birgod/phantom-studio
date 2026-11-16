#include "PhOpenXrPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhOpenXrDeviceResource.hpp"

bool PhOpenXrPlugin::initialize() {
  if (_initialized)
    return false;
  // The headset and the view on it are reflected types: "New Asset" and "Add
  // Component" offer them as soon as this module is loaded.
  _initialized = true;
  return true;
}

void PhOpenXrPlugin::finalize() {
  if (!_initialized)
    return;
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhOpenXrPlugin>("OpenXRPlugin")
      .module("OpenXR")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhOpenXrPlugin::initialize)
      .method("finalize", &PhOpenXrPlugin::finalize);
}
