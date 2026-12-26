#include "PhMIDIPlugin.hpp"

#include "PhMidi.hpp"
#include "PhMidiRecording.hpp"

bool PhMIDIPlugin::initialize() {
  if (_initialized)
    return false;
  // The device and the nodes are reflected types, offered as soon as this
  // module is loaded.
  for (auto &codec : phMidiRecordingCodecs())
    phRegisterSensorRecordingCodec(std::move(codec));
  _initialized = true;
  return true;
}

void PhMIDIPlugin::finalize() {
  if (!_initialized)
    return;
  phUnregisterSensorRecordingCodec(PhMidiFrame::kKind);
  phUnregisterSensorRecordingCodec(PhMidiBytesFrame::kKind);
  _initialized = false;
}
