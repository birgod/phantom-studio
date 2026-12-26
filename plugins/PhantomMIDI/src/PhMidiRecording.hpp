#pragma once

#include <device/sensor/PhSensorRecording.hpp>

#include <memory>
#include <vector>

// How a Sensor Recorder writes what a MIDI Device hears, and a Sensor Playback
// reads it: the notes and knobs, and the system exclusive messages.
std::vector<std::shared_ptr<const PhSensorRecordingCodec>>
phMidiRecordingCodecs();
