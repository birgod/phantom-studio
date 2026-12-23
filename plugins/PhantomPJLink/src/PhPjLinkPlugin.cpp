#include "PhPjLinkPlugin.hpp"

bool PhPjLinkPlugin::initialize() {
  if (_initialized)
    return false;
  // The projector is a reflected device type: "New Asset" offers it as soon as
  // this module is loaded.
  _initialized = true;
  return true;
}

void PhPjLinkPlugin::finalize() {
  if (!_initialized)
    return;
  _initialized = false;
}
