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
  case PhMidiType::Control14:
    return "Fine control";
  case PhMidiType::Registered:
    return "RPN";
  case PhMidiType::NonRegistered:
    return "NRPN";
  }
  return "";
}

bool isFine(PhMidiType type) {
  return type == PhMidiType::Control14 || type == PhMidiType::Registered ||
         type == PhMidiType::NonRegistered;
}

bool hasNumber(PhMidiType type) {
  return type != PhMidiType::ChannelPressure && type != PhMidiType::PitchBend;
}

} // namespace

float PhMidiMessage::level() const {
  if (isFine(type))
    return static_cast<float>(value) / static_cast<float>(kMostBend);
  if (type != PhMidiType::PitchBend)
    return static_cast<float>(value) / 127.0f;
  // As many steps below rest as above but one.
  return value <= kRest ? 0.5f * static_cast<float>(value) / kRest
                        : 0.5f + 0.5f * static_cast<float>(value - kRest) /
                                     (kMostBend - kRest);
}

int PhMidiMessage::valueOf(PhMidiType type, float level) {
  level = std::isnan(level) ? 0.0f : std::clamp(level, 0.0f, 1.0f);
  if (isFine(type))
    return static_cast<int>(std::lround(level * kMostBend));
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

std::vector<std::vector<uint8_t>> phMidiMessages(const PhMidiMessage &message) {
  if (!isFine(message.type))
    return {phMidiEncode(message)};
  const auto status =
      static_cast<uint8_t>(0xB0 | (std::clamp(message.channel, 1, 16) - 1));
  const auto control = [&](int number, int value) {
    return std::vector<uint8_t>{status, static_cast<uint8_t>(number & 0x7F),
                                static_cast<uint8_t>(value & 0x7F)};
  };
  const int value = std::clamp(message.value, 0, kMostBend);
  if (message.type == PhMidiType::Control14) {
    const int number = std::clamp(message.number, 0, 31);
    return {control(number, value >> 7), control(number + 32, value)};
  }
  const int number = std::clamp(message.number, 0, kMostBend);
  const int name = message.type == PhMidiType::Registered ? 100 : 98;
  return {control(name + 1, number >> 7), control(name, number),
          control(6, value >> 7), control(38, value)};
}

std::vector<uint8_t> phMidiEncode(const PhMidiMessage &message) {
  if (isFine(message.type)) {
    std::vector<uint8_t> all;
    for (const auto &bytes : phMidiMessages(message))
      all.insert(all.end(), bytes.begin(), bytes.end());
    return all;
  }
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

PhSensorFields phSensorFields(const PhMidiBytesFrame &frame) {
  return {{"bytes", phMidiHex(frame.bytes)}};
}

std::optional<PhMidiMessage>
PhMidiParameters::take(const PhMidiMessage &message) {
  if (message.type != PhMidiType::Control || message.channel < 1 ||
      message.channel > 16)
    return std::nullopt;
  Channel &channel = _channels[static_cast<size_t>(message.channel - 1)];
  PhMidiMessage whole = message;
  const int number = message.number;
  if (number >= 98 && number <= 101) {
    channel.registered = number >= 100;
    (number % 2 != 0 ? channel.coarseNumber : channel.fineNumber) =
        message.value;
    channel.coarseValue = 0;
    return std::nullopt;
  }
  if (number == 6 || number == 38) {
    if (channel.coarseNumber == 127 && channel.fineNumber == 127)
      return std::nullopt;
    whole.type =
        channel.registered ? PhMidiType::Registered : PhMidiType::NonRegistered;
    whole.number = channel.coarseNumber << 7 | channel.fineNumber;
    if (number == 6)
      channel.coarseValue = message.value;
    whole.value = channel.coarseValue << 7 | (number == 38 ? message.value : 0);
    return whole;
  }
  // The fine half comes after the coarse, and means nothing without it.
  if (number < 32) {
    channel.coarse[static_cast<size_t>(number)] = message.value;
    return std::nullopt;
  }
  if (number < 64) {
    const int coarse = channel.coarse[static_cast<size_t>(number - 32)];
    if (coarse < 0)
      return std::nullopt;
    whole.type = PhMidiType::Control14;
    whole.number = number - 32;
    whole.value = coarse << 7 | message.value;
    return whole;
  }
  return std::nullopt;
}

std::string phMidiHex(const std::vector<uint8_t> &bytes) {
  std::string text;
  for (const uint8_t byte : bytes)
    text += std::format("{}{:02X}", text.empty() ? "" : " ", byte);
  return text;
}

std::optional<std::vector<uint8_t>> phMidiFromHex(std::string_view text) {
  std::vector<uint8_t> bytes;
  int high = -1;
  for (const char c : text) {
    const int digit = c >= '0' && c <= '9'   ? c - '0'
                      : c >= 'a' && c <= 'f' ? c - 'a' + 10
                      : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                             : -1;
    if (digit < 0) {
      if (high >= 0 || (c != ' ' && c != ',' && c != '\n' && c != '\t'))
        return std::nullopt;
      continue;
    }
    if (high < 0) {
      high = digit;
    } else {
      bytes.push_back(static_cast<uint8_t>(high << 4 | digit));
      high = -1;
    }
  }
  return high < 0 ? std::optional(std::move(bytes)) : std::nullopt;
}
