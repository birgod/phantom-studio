#include "PhVmcPlugin.hpp"
#include "PhVmcReceiverResource.hpp"
#include <PhReflection.hpp>

bool PhVmcPlugin::initialize() {
  if (_initialized)
    return false;
  // The receiver is a reflected device type: "New Asset" offers it as soon as
  // this module is loaded.
  _initialized = true;
  return true;
}

void PhVmcPlugin::finalize() {
  if (!_initialized)
    return;
  // Their subscriptions call this module's code, which is unmapped next.
  PhVmcReceiverResource::stopAll();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhVmcPlugin>("VmcPlugin")
      .module("VMC")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhVmcPlugin::initialize)
      .method("finalize", &PhVmcPlugin::finalize);
}
