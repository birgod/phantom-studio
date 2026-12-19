#include "PhVmcPlugin.hpp"

#include "PhVmcReceiverResource.hpp"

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
  _initialized = false;
}
