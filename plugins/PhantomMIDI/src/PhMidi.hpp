#pragma once

#include <device/sensor/PhSensors.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// What a MIDI channel message says. A note-on of velocity 0 is how many
// keyboards say note-off, and is read as one.
enum class PhMidiType : uint8_t {
  NoteOff,
  NoteOn,
  PolyPressure, // aftertouch of one key
  Control,      // a knob, a fader, a pedal
  Program,
  ChannelPressure, // aftertouch of the whole keyboard
  PitchBend,
};

struct PhMidiMessage {
  PhMidiType type = PhMidiType::Control;
  int channel = 1; // 1 to 16
  int number = 0;  // the note, controller or program, 0 to 127
  // Velocity, position or pressure, 0 to 127; a pitch bend's, 0 to 16383 with
  // 8192 at rest.
  int value = 0;

  // `value` as 0 to 1. A pitch bend at rest is exactly 0.5.
  float level() const;
  static int valueOf(PhMidiType type, float level);

  // "Control 21 on channel 1: 64"
  std::string toString() const;

  bool operator==(const PhMidiMessage &) const = default;
};

// Nothing when it is no channel message, or not whole.
std::optional<PhMidiMessage> phMidiParse(const uint8_t *bytes, size_t size);
std::vector<uint8_t> phMidiEncode(const PhMidiMessage &message);

// A message as a MIDI device's sensor publishes it, stamped as it arrived.
struct PhMidiFrame {
  static constexpr const char *kKind = "Midi";
  PhSensorStamp stamp;
  PhMidiMessage message;
};
PhSensorFields phSensorFields(const PhMidiFrame &frame);

using PhMidiSensor = PhSensorOf<PhMidiFrame>;
