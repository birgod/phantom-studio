#include "PhStsProtocol.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>

namespace {

uint8_t checksum(const std::string &packet) {
  unsigned sum = 0;
  for (size_t i = 2; i < packet.size(); ++i)
    sum += static_cast<uint8_t>(packet[i]);
  return static_cast<uint8_t>(~sum & 0xFF);
}

std::string assemble(uint8_t id, uint8_t instruction,
                     const std::vector<uint8_t> &parameters) {
  std::string packet;
  packet.reserve(parameters.size() + 6);
  packet += '\xFF';
  packet += '\xFF';
  packet += static_cast<char>(id);
  packet += static_cast<char>(parameters.size() + 2);
  packet += static_cast<char>(instruction);
  for (const uint8_t p : parameters)
    packet += static_cast<char>(p);
  packet += static_cast<char>(checksum(packet));
  return packet;
}

} // namespace

std::string phStsErrorText(uint8_t error) {
  static const std::pair<uint8_t, const char *> kNames[] = {
      {PhStsError::Voltage, "voltage out of range"},
      {PhStsError::Sensor, "angle sensor fault"},
      {PhStsError::Temperature, "overheated"},
      {PhStsError::Current, "overcurrent"},
      {PhStsError::Load, "overload"},
  };
  std::string text;
  for (const auto &[bit, name] : kNames)
    if (error & bit) {
      if (!text.empty())
        text += ", ";
      text += name;
    }
  const uint8_t unknown = error & ~(PhStsError::Voltage | PhStsError::Sensor |
                                    PhStsError::Temperature |
                                    PhStsError::Current | PhStsError::Load);
  if (unknown) {
    if (!text.empty())
      text += ", ";
    text += std::format("error bits 0x{:02X}", unknown);
  }
  return text;
}

std::string phStsPacket(uint8_t id, PhStsInstruction instruction,
                        std::span<const uint8_t> parameters) {
  return assemble(id, static_cast<uint8_t>(instruction),
                  {parameters.begin(), parameters.end()});
}

std::string phStsSyncWrite(
    uint8_t address, uint8_t length,
    const std::vector<std::pair<uint8_t, std::vector<uint8_t>>> &data) {
  std::vector<uint8_t> parameters = {address, length};
  for (const auto &[id, bytes] : data) {
    parameters.push_back(id);
    for (uint8_t i = 0; i < length; ++i)
      parameters.push_back(i < bytes.size() ? bytes[i] : 0);
  }
  return assemble(kPhStsBroadcast,
                  static_cast<uint8_t>(PhStsInstruction::SyncWrite),
                  parameters);
}

std::string phStsSyncRead(uint8_t address, uint8_t length,
                          std::span<const uint8_t> ids) {
  std::vector<uint8_t> parameters = {address, length};
  parameters.insert(parameters.end(), ids.begin(), ids.end());
  return assemble(kPhStsBroadcast,
                  static_cast<uint8_t>(PhStsInstruction::SyncRead), parameters);
}

bool phStsTakeStatus(std::string &buffer, PhStsStatus &status, int *corrupt) {
  for (;;) {
    // A packet starts at FF FF; a run of more FFs is noise before it (an id
    // is never FF).
    size_t start = 0;
    while (start + 1 < buffer.size() &&
           !(buffer[start] == '\xFF' && buffer[start + 1] == '\xFF'))
      ++start;
    while (start + 2 < buffer.size() && buffer[start + 2] == '\xFF')
      ++start;
    buffer.erase(0, start);
    if (buffer.size() < 4)
      return false;
    const size_t length = static_cast<uint8_t>(buffer[3]);
    if (length < 2) {
      buffer.erase(0, 1); // no room for the error byte and checksum: not one
      continue;
    }
    if (buffer.size() < length + 4)
      return false;
    const std::string packet = buffer.substr(0, length + 3);
    if (checksum(packet) != static_cast<uint8_t>(buffer[length + 3])) {
      if (corrupt)
        ++*corrupt;
      buffer.erase(0, 1); // resynchronise on the next FF FF
      continue;
    }
    status.id = static_cast<uint8_t>(buffer[2]);
    status.error = static_cast<uint8_t>(buffer[4]);
    status.parameters.assign(buffer.begin() + 5, buffer.begin() + length + 3);
    buffer.erase(0, length + 4);
    return true;
  }
}

int phStsDecodeSigned(uint16_t raw, int signBit) {
  const int magnitude = raw & ((1u << signBit) - 1);
  return (raw >> signBit) & 1 ? -magnitude : magnitude;
}

uint16_t phStsEncodeSigned(int value, int signBit) {
  const int limit = (1 << signBit) - 1;
  const int magnitude = std::min(std::abs(value), limit);
  return static_cast<uint16_t>(magnitude | (value < 0 ? 1u << signBit : 0u));
}
