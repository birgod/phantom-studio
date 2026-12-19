#include "PhFeetechPlugin.hpp"

#include "PhFeetechBusResource.hpp"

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
  _initialized = false;
}
