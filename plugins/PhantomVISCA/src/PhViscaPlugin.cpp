#include "PhViscaPlugin.hpp"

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
