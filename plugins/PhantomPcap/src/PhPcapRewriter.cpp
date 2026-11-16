#include "PhPcapRewriter.hpp"

#include "PhPcapPacket.hpp"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <format>
#include <string_view>

#include <pcap/dlt.h>

namespace {

uint16_t read16(const uint8_t *p) {
  return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

void write16(uint8_t *p, uint16_t value) {
  p[0] = static_cast<uint8_t>(value >> 8);
  p[1] = static_cast<uint8_t>(value);
}

// The Internet checksum's running sum of big-endian words, an odd last byte as
// the top of a word. Only whole data goes through here: `sum` carries on
// between calls with even lengths in all but the last.
uint32_t addWords(uint32_t sum, const uint8_t *data, size_t size) {
  size_t i = 0;
  for (; i + 1 < size; i += 2)
    sum += read16(data + i);
  if (i < size)
    sum += uint32_t(data[i]) << 8;
  return sum;
}

uint16_t fold(uint32_t sum) {
  while (sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  return static_cast<uint16_t>(~sum);
}

uint16_t ipv4HeaderChecksum(const uint8_t *header, size_t size) {
  return fold(addWords(0, header, size));
}

// UDP's over its pseudo-header and everything it carries. A result of zero is
// sent as all ones: zero on the wire says there is none.
uint16_t udpChecksum(const uint8_t *addresses, size_t addressBytes,
                     const uint8_t *udp, size_t length) {
  uint32_t sum = addWords(0, addresses, addressBytes);
  sum += 17;
  sum += static_cast<uint32_t>(length);
  sum = addWords(sum, udp, length);
  const uint16_t result = fold(sum);
  return result == 0 ? 0xffff : result;
}

// RFC 1624: a checksum carried across a change, without the data it covers.
uint16_t carryChecksum(uint16_t checksum, const uint8_t *before,
                       const uint8_t *after, size_t size) {
  uint32_t sum = static_cast<uint16_t>(~checksum);
  for (size_t i = 0; i + 1 < size; i += 2) {
    sum += static_cast<uint16_t>(~read16(before + i));
    sum += read16(after + i);
  }
  const uint16_t result = fold(sum);
  return result == 0 ? 0xffff : result;
}

bool isGroupIp(int version, const uint8_t *destination) {
  if (version == 4)
    return (destination[0] & 0xf0) == 0xe0 || // 224.0.0.0/4
           (destination[0] == 255 && destination[1] == 255 &&
            destination[2] == 255 && destination[3] == 255);
  return destination[0] == 0xff;
}

bool isControlPort(uint16_t port) {
  return port == 67 || port == 68 || port == 546 || port == 547;
}

bool matches(const PhIpAddress &address, int version) {
  return address.family() ==
         (version == 4 ? PhIpAddress::Family::IPv4 : PhIpAddress::Family::IPv6);
}

std::optional<uint16_t> readPort(std::string_view text) {
  while (!text.empty() && text.front() == ' ')
    text.remove_prefix(1);
  while (!text.empty() && text.back() == ' ')
    text.remove_suffix(1);
  int value = 0;
  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size() || value < 1 ||
      value > 65535)
    return std::nullopt;
  return static_cast<uint16_t>(value);
}

} // namespace

uint32_t phPcapChecksumAdd(uint32_t sum, const uint8_t *data, size_t size) {
  return addWords(sum, data, size);
}

uint16_t phPcapChecksumFinish(uint32_t sum) { return fold(sum); }

std::set<uint16_t> phPcapReadPortList(const std::string &text,
                                      std::string &problem) {
  std::set<uint16_t> ports;
  size_t at = 0;
  while (at <= text.size()) {
    const size_t end = std::min(text.find_first_of(",; ", at), text.size());
    const std::string_view entry(text.data() + at, end - at);
    at = end + 1;
    if (entry.empty())
      continue;
    if (const auto port = readPort(entry))
      ports.insert(*port);
    else if (problem.empty())
      problem = std::format("\"{}\" is not a port.", entry);
  }
  return ports;
}

PhPcapRewrite phPcapRewrite(const PhPcapFrame &frame,
                            const PhPcapRewriteRules &rules,
                            std::vector<uint8_t> &out) {
  if (frame.captured < frame.wireLength)
    return PhPcapRewrite::Truncated;

  PhPcapLocation at;
  switch (phPcapLocate(frame, at)) {
  case PhPcapParse::Datagram:
    break;
  case PhPcapParse::Truncated:
    return PhPcapRewrite::Truncated;
  case PhPcapParse::Malformed:
    return PhPcapRewrite::Malformed;
  default:
    return PhPcapRewrite::NotUdp;
  }

  const uint8_t *const in = frame.data;
  const bool isV4 = at.ipVersion == 4;
  const size_t addressBytes = isV4 ? 4 : 16;
  const size_t sourceAt = at.ip + (isV4 ? 12 : 8);
  const size_t destinationAt = sourceAt + addressBytes;

  size_t udpLength = 0;
  if (at.first) {
    if (at.upper + 8 > at.ipEnd)
      return PhPcapRewrite::Truncated;
    if (isControlPort(read16(in + at.upper)) ||
        isControlPort(read16(in + at.upper + 2)))
      return PhPcapRewrite::Control;
    if (!at.fragment) {
      udpLength = read16(in + at.upper + 4);
      if (udpLength < 8)
        return PhPcapRewrite::Malformed;
      if (at.upper + udpLength > at.ipEnd)
        return PhPcapRewrite::Truncated;
    }
  }

  const bool isEthernet = frame.linkType == DLT_EN10MB;
  const bool toGroup = (isEthernet && (in[0] & 1) != 0) ||
                       isGroupIp(at.ipVersion, in + destinationAt);
  const bool changeDestination = rules.destinationIp && !toGroup;
  if ((changeDestination && !matches(*rules.destinationIp, at.ipVersion)) ||
      (rules.sourceIp && !matches(*rules.sourceIp, at.ipVersion)))
    return PhPcapRewrite::WrongVersion;

  out.assign(in, in + frame.captured);
  uint8_t *const bytes = out.data();

  if (isEthernet) {
    if (rules.destinationMac && !toGroup)
      std::memcpy(bytes, rules.destinationMac->data(), 6);
    if (rules.sourceMac)
      std::memcpy(bytes + 6, rules.sourceMac->data(), 6);
  }
  if (changeDestination)
    std::memcpy(bytes + destinationAt, rules.destinationIp->bytes().data(),
                addressBytes);
  if (rules.sourceIp)
    std::memcpy(bytes + sourceAt, rules.sourceIp->bytes().data(), addressBytes);
  if (at.first) {
    const uint16_t port = read16(in + at.upper + 2);
    if (const auto mapped = rules.ports.find(port); mapped != rules.ports.end())
      write16(bytes + at.upper + 2, mapped->second);
  }

  if (isV4) {
    const size_t headerSize = at.upper - at.ip;
    write16(bytes + at.ip + 10, 0);
    write16(bytes + at.ip + 10, ipv4HeaderChecksum(bytes + at.ip, headerSize));
  }

  if (at.first) {
    const uint16_t recorded = read16(in + at.upper + 6);
    // Zero is IPv4's "none". IPv6 has no such thing, so there it is one
    // missing.
    if (!isV4 || recorded != 0) {
      if (!at.fragment) {
        write16(bytes + at.upper + 6, 0);
        write16(bytes + at.upper + 6,
                udpChecksum(bytes + sourceAt, addressBytes * 2,
                            bytes + at.upper, udpLength));
      } else {
        uint16_t carried = carryChecksum(recorded, in + sourceAt,
                                         bytes + sourceAt, addressBytes * 2);
        carried =
            carryChecksum(carried, in + at.upper + 2, bytes + at.upper + 2, 2);
        write16(bytes + at.upper + 6, carried);
      }
    }
  }
  return PhPcapRewrite::Send;
}

std::optional<std::array<uint8_t, 6>> phPcapReadMac(const std::string &text) {
  std::array<uint8_t, 6> mac{};
  std::string_view rest(text);
  for (size_t i = 0; i < mac.size(); ++i) {
    unsigned value = 0;
    if (rest.size() < 2)
      return std::nullopt;
    const auto [end, error] =
        std::from_chars(rest.data(), rest.data() + 2, value, 16);
    if (error != std::errc{} || end != rest.data() + 2)
      return std::nullopt;
    mac[i] = static_cast<uint8_t>(value);
    rest.remove_prefix(2);
    if (i + 1 < mac.size()) {
      if (rest.empty() || (rest.front() != ':' && rest.front() != '-'))
        return std::nullopt;
      rest.remove_prefix(1);
    }
  }
  if (!rest.empty())
    return std::nullopt;
  return mac;
}

std::map<uint16_t, uint16_t> phPcapReadPortMap(const std::string &text,
                                               std::string &problem) {
  std::map<uint16_t, uint16_t> map;
  size_t at = 0;
  while (at <= text.size()) {
    const size_t end = std::min(text.find_first_of(",;", at), text.size());
    const std::string_view entry(text.data() + at, end - at);
    at = end + 1;
    if (entry.find_first_not_of(' ') == std::string_view::npos)
      continue;
    const size_t equals = entry.find('=');
    const auto from = equals == std::string_view::npos
                          ? std::nullopt
                          : readPort(entry.substr(0, equals));
    const auto to = equals == std::string_view::npos
                        ? std::nullopt
                        : readPort(entry.substr(equals + 1));
    if (from && to)
      map[*from] = *to;
    else if (problem.empty())
      problem = std::format("Port map entry \"{}\" is not from=to.", entry);
  }
  return map;
}
