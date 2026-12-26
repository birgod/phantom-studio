#include "PhRttrpPlugin.hpp"

bool PhRttrpPlugin::initialize() {
  if (_initialized)
    return false;
  // Everything here is a reflected type: the editor offers it as soon as this
  // module is loaded.
  _initialized = true;
  return true;
}

void PhRttrpPlugin::finalize() {
  if (!_initialized)
    return;
  _initialized = false;
}
