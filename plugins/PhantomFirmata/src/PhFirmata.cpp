#include "PhFirmata.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace PhFirmata {

namespace {

constexpr uint8_t kEnd = 0xF7;
constexpr char kNone = 0x7F; // no channel; the end of a pin's modes
// Far more than a board of 128 pins has to say.
constexpr size_t kMostData = 8192;

std::string bytes(std::initializer_list<int> values) {
  std::string out;
  for (const int value : values)
    out += static_cast<char>(value);
  return out;
}

std::string pair(int value) {
  return bytes({value & 0x7F, (value >> 7) & 0x7F});
}

std::string sysex(Feature feature, const std::string &data = {}) {
  return bytes({Sysex, feature}) + data + static_cast<char>(kEnd);
}

// Data bytes of the messages that are not Sysex. -1: not one of the protocol.
int dataOf(uint8_t kind) {
  switch (kind) {
  case DigitalPort:
  case AnalogValue:
  case Version:
    return 2;
  default:
    return -1;
  }
}

} // namespace

std::vector<Message> Reader::feed(const std::string &bytes) {
  std::vector<Message> messages;
  for (const char c : bytes) {
    const auto byte = static_cast<uint8_t>(c);
    if (byte < 0x80) {
      if (_kind == 0)
        continue;
      _data += c;
      if (_kind != Sysex && static_cast<int>(_data.size()) == dataOf(_kind)) {
        messages.push_back({_kind, _channel, std::exchange(_data, {})});
        _kind = 0;
      } else if (_data.size() > kMostData) {
        _kind = 0;
      }
      continue;
    }
    if (byte == kEnd) {
      if (_kind == Sysex && !_data.empty())
        messages.push_back(
            {Sysex, 0, _data.substr(1), static_cast<uint8_t>(_data.front())});
      _kind = 0;
      continue;
    }
    // One that begins ends any that was cut short.
    _data.clear();
    _kind = byte < 0xF0 ? byte & 0xF0 : byte;
    _channel = byte < 0xF0 ? byte & 0x0F : 0;
    if (_kind != Sysex && dataOf(_kind) < 0)
      _kind = 0;
  }
  return messages;
}

std::string setMode(int pin, int mode) { return bytes({SetMode, pin, mode}); }

std::string digitalPort(int port, uint8_t levels) {
  return bytes({DigitalPort | port}) + pair(levels);
}

std::string analogValue(int pin, uint32_t value) {
  if (pin < 16 && value < 1u << 14)
    return bytes({AnalogValue | pin}) + pair(static_cast<int>(value));
  std::string data = bytes({pin}) + pair(static_cast<int>(value & 0x3FFF));
  for (value >>= 14; value != 0; value >>= 7)
    data += static_cast<char>(value & 0x7F);
  return sysex(ExtendedAnalog, data);
}

std::string reportPort(int port) { return bytes({ReportPort | port, 1}); }

std::string reportAnalog(int channel, bool on) {
  return bytes({ReportAnalog | channel, on ? 1 : 0});
}

std::string askVersion() { return bytes({Version}); }
std::string askFirmware() { return sysex(Firmware); }
std::string askPins() { return sysex(CapabilityQuery) + sysex(MappingQuery); }

std::string samplingInterval(int milliseconds) {
  return sysex(SamplingInterval, pair(milliseconds));
}

std::string servoConfig(int pin, int minPulse, int maxPulse) {
  return sysex(ServoConfig, bytes({pin}) + pair(minPulse) + pair(maxPulse));
}

std::string i2cConfig() { return sysex(I2cConfig, pair(0)); }

std::string i2cWrite(int address, const std::string &sent) {
  std::string data = bytes({address & 0x7F, 0});
  for (const char c : sent)
    data += pair(static_cast<uint8_t>(c));
  return sysex(I2cRequest, data);
}

std::string i2cRead(int address, std::optional<uint8_t> from, size_t count) {
  constexpr int kReadOnce = 1 << 3;
  constexpr int kKeepBus = 1 << 6;
  std::string data =
      bytes({address & 0x7F, from ? kReadOnce | kKeepBus : kReadOnce});
  if (from)
    data += pair(*from);
  return sysex(I2cRequest, data + pair(static_cast<int>(count)));
}

int numberIn(const std::string &data, size_t at) {
  if (at + 1 >= data.size())
    return 0;
  return data[at] | data[at + 1] << 7;
}

std::string bytesIn(const std::string &data, size_t from) {
  std::string out;
  for (size_t at = from; at + 1 < data.size(); at += 2)
    out += static_cast<char>(numberIn(data, at));
  return out;
}

std::string firmwareIn(const std::string &data) {
  if (data.size() < 2)
    return "Firmata";
  std::string name = bytesIn(data, 2);
  // An old one says the file it was made from.
  if (const size_t suffix = name.rfind(".ino"); suffix != std::string::npos)
    name.resize(suffix);
  std::erase_if(name, [](char c) { return c < 0x20 || c > 0x7E; });
  return std::format("{} {}.{}", name.empty() ? "Firmata" : name,
                     static_cast<int>(data[0]), static_cast<int>(data[1]));
}

std::vector<Pin> pinsIn(const std::string &capabilities) {
  std::vector<Pin> pins;
  Pin pin;
  for (size_t at = 0; at < capabilities.size();) {
    if (capabilities[at] == kNone) {
      pins.push_back(std::exchange(pin, {}));
      ++at;
    } else if (at + 1 < capabilities.size()) {
      pin.modes[capabilities[at]] = capabilities[at + 1];
      at += 2;
    } else {
      break;
    }
  }
  return pins;
}

void readMapping(const std::string &mapping, std::vector<Pin> &pins) {
  for (size_t at = 0; at < std::min(mapping.size(), pins.size()); ++at)
    pins[at].channel = mapping[at] == kNone ? -1 : mapping[at];
}

} // namespace PhFirmata
