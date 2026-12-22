#include "PhMIDIPlugin.hpp"

bool PhMIDIPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to register by hand: the device and the nodes are reflected types,
  // offered as soon as this module is loaded.
  _initialized = true;
  return true;
}

void PhMIDIPlugin::finalize() {
  if (!_initialized)
    return;
  _initialized = false;
}
