#include "PhFreeD.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

constexpr uint8_t kMessageD1 = 0xD1;
constexpr double kUnitsPerDegree = 32768.0;
constexpr double kUnitsPerMillimetre = 64.0;
constexpr int32_t kMost24 = 0x7FFFFF;
constexpr int32_t kLeast24 = -0x800000;

uint8_t checksumOf(const uint8_t *message, size_t size) {
  uint8_t sum = 0x40;
  for (size_t i = 0; i < size; ++i)
    sum = static_cast<uint8_t>(sum - message[i]);
  return sum;
}

void put24(std::string &out, uint32_t value) {
  out.push_back(static_cast<char>((value >> 16) & 0xFF));
  out.push_back(static_cast<char>((value >> 8) & 0xFF));
  out.push_back(static_cast<char>(value & 0xFF));
}

void putSigned(std::string &out, double value) {
  const auto units = static_cast<int32_t>(
      std::clamp(std::round(value), static_cast<double>(kLeast24),
                 static_cast<double>(kMost24)));
  put24(out, static_cast<uint32_t>(units));
}

uint32_t take24(const uint8_t *at) {
  return (static_cast<uint32_t>(at[0]) << 16) |
         (static_cast<uint32_t>(at[1]) << 8) | static_cast<uint32_t>(at[2]);
}

double takeSigned(const uint8_t *at) {
  const uint32_t raw = take24(at);
  // Bit 23 is the sign.
  return static_cast<double>(raw & 0x800000
                                 ? static_cast<int32_t>(raw) - 0x1000000
                                 : static_cast<int32_t>(raw));
}

} // namespace

std::string phFreeDEncode(const PhFreeDPacket &packet) {
  std::string out;
  out.reserve(kPhFreeDPacketSize);
  out.push_back(static_cast<char>(kMessageD1));
  out.push_back(static_cast<char>(packet.camera));
  putSigned(out, packet.pan * kUnitsPerDegree);
  putSigned(out, packet.tilt * kUnitsPerDegree);
  putSigned(out, packet.roll * kUnitsPerDegree);
  putSigned(out, packet.x * kUnitsPerMillimetre);
  putSigned(out, packet.y * kUnitsPerMillimetre);
  putSigned(out, packet.height * kUnitsPerMillimetre);
  put24(out, packet.zoom & 0xFFFFFF);
  put24(out, packet.focus & 0xFFFFFF);
  out.push_back(static_cast<char>(packet.spare >> 8));
  out.push_back(static_cast<char>(packet.spare & 0xFF));
  out.push_back(static_cast<char>(
      checksumOf(reinterpret_cast<const uint8_t *>(out.data()), out.size())));
  return out;
}

std::vector<PhFreeDPacket> phFreeDDecode(const std::string &data,
                                         int *rejected) {
  std::vector<PhFreeDPacket> packets;
  const auto *bytes = reinterpret_cast<const uint8_t *>(data.data());
  size_t i = 0;
  while (i + kPhFreeDPacketSize <= data.size()) {
    const uint8_t *m = bytes + i;
    if (m[0] != kMessageD1) {
      ++i;
      continue;
    }
    if (checksumOf(m, kPhFreeDPacketSize - 1) != m[kPhFreeDPacketSize - 1]) {
      if (rejected)
        ++*rejected;
      ++i;
      continue;
    }
    PhFreeDPacket packet;
    packet.camera = m[1];
    packet.pan = takeSigned(m + 2) / kUnitsPerDegree;
    packet.tilt = takeSigned(m + 5) / kUnitsPerDegree;
    packet.roll = takeSigned(m + 8) / kUnitsPerDegree;
    packet.x = takeSigned(m + 11) / kUnitsPerMillimetre;
    packet.y = takeSigned(m + 14) / kUnitsPerMillimetre;
    packet.height = takeSigned(m + 17) / kUnitsPerMillimetre;
    packet.zoom = take24(m + 20);
    packet.focus = take24(m + 23);
    packet.spare = static_cast<uint16_t>((m[26] << 8) | m[27]);
    packets.push_back(packet);
    i += kPhFreeDPacketSize;
  }
  return packets;
}

PhVector3f phFreeDPosition(const PhFreeDPacket &packet) {
  return PhVector3f(static_cast<float>(packet.x * 0.001),
                    static_cast<float>(packet.height * 0.001),
                    static_cast<float>(packet.y * 0.001));
}

PhQuaternionf phFreeDRotation(const PhFreeDPacket &packet) {
  constexpr double kRadian = std::numbers::pi / 180.0;
  // A positive turn about +y takes +z towards +x: to the right, as a pan is.
  // One about +x takes +z downwards, and one about +z takes +x upwards: the
  // opposite of a tilt and a roll.
  return PhQuaternionf::fromEulerYXZ(
      PhVector3f(static_cast<float>(-packet.tilt * kRadian),
                 static_cast<float>(packet.pan * kRadian),
                 static_cast<float>(-packet.roll * kRadian)));
}
