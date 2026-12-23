#include "PhStreamDeckPlugin.hpp"

bool PhStreamDeckPlugin::initialize() {
  if (_initialized)
    return false;
  // The deck is a reflected device type: "New Asset" offers it as soon as this
  // module is loaded.
  _initialized = true;
  return true;
}

void PhStreamDeckPlugin::finalize() {
  if (!_initialized)
    return;
  _initialized = false;
}
