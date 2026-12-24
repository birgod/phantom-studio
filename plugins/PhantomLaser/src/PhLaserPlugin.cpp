#include "PhLaserPlugin.hpp"

bool PhLaserPlugin::initialize() {
  if (_initialized)
    return false;
  // Everything here is a reflected type: the editor offers it as soon as this
  // module is loaded.
  _initialized = true;
  return true;
}

void PhLaserPlugin::finalize() {
  if (!_initialized)
    return;
  _initialized = false;
}
