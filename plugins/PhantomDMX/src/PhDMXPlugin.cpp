#include "PhDMXPlugin.hpp"

#include "PhDmxInputResource.hpp"
#include "PhDmxRecording.hpp"

bool PhDMXPlugin::initialize() {
  if (_initialized)
    return false;
  // The devices and the nodes are reflected types, offered as soon as this
  // module is loaded.
  phRegisterSensorRecordingCodec(phDmxRecordingCodec());
  _initialized = true;
  return true;
}

void PhDMXPlugin::finalize() {
  if (!_initialized)
    return;
  phUnregisterSensorRecordingCodec(PhDmxFrame::kKind);
  _initialized = false;
}
