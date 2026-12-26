#pragma once

#include <device/sensor/PhSensorRecording.hpp>

#include <memory>

// How a Sensor Recorder writes what a DMX Input hears, and a Sensor Playback
// reads it: each universe a channel of its own, and each message all of its
// levels. However it came -- sACN, Art-Net, USB -- a take is the same.
std::shared_ptr<const PhSensorRecordingCodec> phDmxRecordingCodec();
