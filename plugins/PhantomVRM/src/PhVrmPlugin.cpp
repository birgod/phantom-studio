#include "PhVrmPlugin.hpp"

#include <reflection/PhReflection.hpp>

bool PhVrmPlugin::initialize() {
  if (_initialized)
    return false;
  // The asset type and the component are reflected: a .vrm imports as soon as
  // this module is loaded.
  _initialized = true;
  return true;
}

void PhVrmPlugin::finalize() { _initialized = false; }

PH_REGISTRATION {
  PhType<PhVrmPlugin>("VrmPlugin")
      .module("VRM")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhVrmPlugin::initialize)
      .method("finalize", &PhVrmPlugin::finalize);
}
