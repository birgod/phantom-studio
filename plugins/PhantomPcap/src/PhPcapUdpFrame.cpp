#include "PhPcapUdpFrame.hpp"

#include "PhPcapRewriter.hpp"

#include <cstring>

namespace {
constexpr size_t kIp = 14;
constexpr size_t kUdp = 34;

void put16(uint8_t *to, size_t value) {
  to[0] = static_cast<uint8_t>(value >> 8);
  to[1] = static_cast<uint8_t>(value);
}
} // namespace

std::array<uint8_t, kPhPcapUdpHeaderSize>
phPcapUdpFrameHeader(const PhPcapIpv4 &source, uint16_t sourcePort,
                     const PhPcapIpv4 &destination, uint16_t destinationPort,
                     const void *payload, size_t size) {
  std::array<uint8_t, kPhPcapUdpHeaderSize> header{};
  uint8_t *const out = header.data();

  // Locally administered and unicast: nothing on any network has these.
  out[0] = 0x02;
  out[5] = 0x02;
  out[6] = 0x02;
  out[11] = 0x01;
  put16(out + 12, 0x0800);

  uint8_t *const ip = out + kIp;
  ip[0] = 0x45;
  put16(ip + 2, 20 + 8 + size);
  put16(ip + 6, 0x4000); // don't fragment: it never was
  ip[8] = 64;
  ip[9] = 17;
  std::memcpy(ip + 12, source.data(), 4);
  std::memcpy(ip + 16, destination.data(), 4);
  put16(ip + 10, phPcapChecksumFinish(phPcapChecksumAdd(0, ip, 20)));

  uint8_t *const udp = out + kUdp;
  put16(udp, sourcePort);
  put16(udp + 2, destinationPort);
  put16(udp + 4, 8 + size);

  uint32_t sum = phPcapChecksumAdd(0, ip + 12, 8);
  sum += 17;
  sum += static_cast<uint32_t>(8 + size);
  sum = phPcapChecksumAdd(sum, udp, 8);
  sum = phPcapChecksumAdd(sum, static_cast<const uint8_t *>(payload), size);
  const uint16_t checksum = phPcapChecksumFinish(sum);
  // Zero on the wire says there is none.
  put16(udp + 6, checksum == 0 ? 0xffff : checksum);
  return header;
}
