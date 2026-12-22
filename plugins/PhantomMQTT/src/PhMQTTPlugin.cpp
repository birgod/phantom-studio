#include "PhMQTTPlugin.hpp"

bool PhMQTTPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to register by hand: the device and the node are reflected types,
  // offered as soon as this module is loaded.
  _initialized = true;
  return true;
}

void PhMQTTPlugin::finalize() {
  if (!_initialized)
    return;
  _initialized = false;
}
