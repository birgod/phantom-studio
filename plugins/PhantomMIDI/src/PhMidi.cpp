#include "PhMidi.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace {

constexpr int kRest = 8192; // of a pitch bend
constexpr int kMostBend = 16383;

const char *nameOf(PhMidiType type) {
  switch (type) {
  case PhMidiType::NoteOff:
    return "Note off";
  case PhMidiType::NoteOn:
    return "Note on";
  case PhMidiType::PolyPressure:
    return "Key pressure";
  case PhMidiType::Control:
    return "Control";
  case PhMidiType::Program:
    return "Program";
  case PhMidiType::ChannelPressure:
    return "Pressure";
  case PhMidiType::PitchBend:
    return "Pitch bend";
  }
  return "";
}

bool hasNumber(PhMidiType type) {
  return type != PhMidiType::ChannelPressure && type != PhMidiType::PitchBend;
}

} // namespace

float PhMidiMessage::level() const {
  if (type != PhMidiType::PitchBend)
    return static_cast<float>(value) / 127.0f;
  // As many steps below rest as above but one.
  return value <= kRest ? 0.5f * static_cast<float>(value) / kRest
                        : 0.5f + 0.5f * static_cast<float>(value - kRest) /
                                     (kMostBend - kRest);
}

int PhMidiMessage::valueOf(PhMidiType type, float level) {
  level = std::isnan(level) ? 0.0f : std::clamp(level, 0.0f, 1.0f);
  if (type != PhMidiType::PitchBend)
    return static_cast<int>(std::lround(level * 127.0f));
  return static_cast<int>(std::lround(
      level <= 0.5f ? level * 2.0f * kRest
                    : kRest + (level - 0.5f) * 2.0f * (kMostBend - kRest)));
}

std::string PhMidiMessage::toString() const {
  if (type == PhMidiType::Program)
    return std::format("Program {} on channel {}", number, channel);
  if (!hasNumber(type))
    return std::format("{} on channel {}: {}", nameOf(type), channel, value);
  return std::format("{} {} on channel {}: {}", nameOf(type), number, channel,
                     value);
}

std::optional<PhMidiMessage> phMidiParse(const uint8_t *bytes, size_t size) {
  if (size == 0 || bytes[0] < 0x80 || bytes[0] >= 0xF0)
    return std::nullopt;
  PhMidiMessage m;
  m.type = static_cast<PhMidiType>((bytes[0] >> 4) - 8);
  m.channel = (bytes[0] & 0x0F) + 1;
  const bool one =
      m.type == PhMidiType::Program || m.type == PhMidiType::ChannelPressure;
  if (size < (one ? 2u : 3u) || bytes[1] > 127 || (!one && bytes[2] > 127))
    return std::nullopt;
  switch (m.type) {
  case PhMidiType::Program:
    m.number = bytes[1];
    break;
  case PhMidiType::ChannelPressure:
    m.value = bytes[1];
    break;
  case PhMidiType::PitchBend:
    m.value = bytes[1] | bytes[2] << 7;
    break;
  default:
    m.number = bytes[1];
    m.value = bytes[2];
    if (m.type == PhMidiType::NoteOn && m.value == 0)
      m.type = PhMidiType::NoteOff;
    break;
  }
  return m;
}

std::vector<uint8_t> phMidiEncode(const PhMidiMessage &message) {
  const auto seven = [](int v) {
    return static_cast<uint8_t>(std::clamp(v, 0, 127));
  };
  const auto status =
      static_cast<uint8_t>((static_cast<int>(message.type) + 8) << 4 |
                           (std::clamp(message.channel, 1, 16) - 1));
  switch (message.type) {
  case PhMidiType::Program:
    return {status, seven(message.number)};
  case PhMidiType::ChannelPressure:
    return {status, seven(message.value)};
  case PhMidiType::PitchBend: {
    const int bend = std::clamp(message.value, 0, kMostBend);
    return {status, static_cast<uint8_t>(bend & 0x7F),
            static_cast<uint8_t>(bend >> 7)};
  }
  default:
    return {status, seven(message.number), seven(message.value)};
  }
}

PhSensorFields phSensorFields(const PhMidiFrame &frame) {
  return {{"type", std::string(nameOf(frame.message.type))},
          {"channel", double(frame.message.channel)},
          {"number", double(frame.message.number)},
          {"value", double(frame.message.value)}};
}
