#include "PhRealsensePlugin.hpp"

#include "PhRealsenseDeviceResource.hpp"

bool PhRealsensePlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to register by hand: the device resource is a reflected type, so
  // the asset browser offers it and the engine's sensor consumers take it as
  // soon as this module is loaded.
  _initialized = true;
  return true;
}

void PhRealsensePlugin::finalize() {
  if (!_initialized)
    return;
  _initialized = false;
}
