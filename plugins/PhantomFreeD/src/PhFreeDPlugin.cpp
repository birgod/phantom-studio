#include "PhFreeDPlugin.hpp"
#include "PhFreeDReceiverResource.hpp"
#include <PhReflection.hpp>

bool PhFreeDPlugin::initialize() {
  if (_initialized)
    return false;
  // The receiver is a reflected device type: "New Asset" offers it as soon as
  // this module is loaded.
  _initialized = true;
  return true;
}

void PhFreeDPlugin::finalize() {
  if (!_initialized)
    return;
  // Their subscriptions call this module's code, which is unmapped next.
  PhFreeDReceiverResource::stopAll();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhFreeDPlugin>("FreeDPlugin")
      .module("FreeD")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhFreeDPlugin::initialize)
      .method("finalize", &PhFreeDPlugin::finalize);
}
