#include "PhFreeDPlugin.hpp"
#include "PhFreeDReceiverResource.hpp"
#include "PhFreeDSenderComponent3d.hpp"
#include <PhReflection.hpp>

bool PhFreeDPlugin::initialize() {
  if (_initialized)
    return false;
  // The receiver is a reflected device type and the sender a component: "New
  // Asset" and Add Component offer them as soon as this module is loaded.
  _initialized = true;
  return true;
}

void PhFreeDPlugin::finalize() {
  if (!_initialized)
    return;
  // Their subscriptions call this module's code, which is unmapped next.
  PhFreeDReceiverResource::stopAll();
  // Their threads run this module's code too.
  PhFreeDSenderComponent3d::stopAll();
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
