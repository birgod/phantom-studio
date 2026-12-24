#include "PhHomeAssistantPlugin.hpp"

bool PhHomeAssistantPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to register by hand: the asset and the nodes are reflected types,
  // offered as soon as this module is loaded.
  _initialized = true;
  return true;
}

void PhHomeAssistantPlugin::finalize() {
  if (!_initialized)
    return;
  _initialized = false;
}
