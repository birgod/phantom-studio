#pragma once

#include <device/sensor/PhSensors.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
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
  // Not messages of their own but several controllers that belong together
  // (PhMidiParameters): two that make one finer, and the parameters an
  // instrument has besides, by number.
  Control14,
  Registered,    // RPN
  NonRegistered, // NRPN
};

struct PhMidiMessage {
  PhMidiType type = PhMidiType::Control;
  int channel = 1; // 1 to 16
  // The note, controller or program, 0 to 127; a finer controller's, 0 to 31; a
  // parameter's, 0 to 16383.
  int number = 0;
  // Velocity (of a key let go, how fast), position or pressure, 0 to 127; a
  // pitch bend's, 0 to 16383 with 8192 at rest; a finer one's, 0 to 16383.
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
// Those of several controllers are their bytes one after the other; each
// message is sent by itself (phMidiMessages).
std::vector<uint8_t> phMidiEncode(const PhMidiMessage &message);
std::vector<std::vector<uint8_t>> phMidiMessages(const PhMidiMessage &message);

// Puts together what comes as several controllers.
class PhMidiParameters {
public:
  // A Control message: what it completes, if anything.
  std::optional<PhMidiMessage> take(const PhMidiMessage &message);

private:
  struct Channel {
    std::array<int, 32> coarse{}; // -1 until heard
    int coarseNumber = 127;       // 127, 127 is none
    int fineNumber = 127;
    bool registered = true;
    int coarseValue = 0;
    Channel() { coarse.fill(-1); }
  };
  std::array<Channel, 16> _channels;
};

// "F0 7E 7F 06 01 F7", as manuals write them.
std::string phMidiHex(const std::vector<uint8_t> &bytes);
// Nothing when it is no such text.
std::optional<std::vector<uint8_t>> phMidiFromHex(std::string_view text);

// A message as a MIDI device's sensor publishes it, stamped as it arrived.
struct PhMidiFrame {
  static constexpr const char *kKind = "Midi";
  PhSensorStamp stamp;
  PhMidiMessage message;
};
PhSensorFields phSensorFields(const PhMidiFrame &frame);

using PhMidiSensor = PhSensorOf<PhMidiFrame>;

// A system exclusive message, whole, from F0 to F7.
struct PhMidiBytesFrame {
  static constexpr const char *kKind = "MidiBytes";
  PhSensorStamp stamp;
  std::vector<uint8_t> bytes;
};
PhSensorFields phSensorFields(const PhMidiBytesFrame &frame);

using PhMidiBytesSensor = PhSensorOf<PhMidiBytesFrame>;
