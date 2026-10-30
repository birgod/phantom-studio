#include "PhFeetechPlugin.hpp"
#include "PhFeetechBusResource.hpp"
#include <PhReflection.hpp>

bool PhFeetechPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to register by hand: the bus is a reflected device type, offered
  // by "New Asset" as soon as this module is loaded.
  _initialized = true;
  return true;
}

void PhFeetechPlugin::finalize() {
  if (!_initialized)
    return;
  // The bus threads run this module's code, which is unmapped right after
  // this returns. Stopping them leaves the servos limp.
  PhFeetechBusResource::stopAll();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhFeetechPlugin>("FeetechPlugin")
      .module("Feetech")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhFeetechPlugin::initialize)
      .method("finalize", &PhFeetechPlugin::finalize);
}
