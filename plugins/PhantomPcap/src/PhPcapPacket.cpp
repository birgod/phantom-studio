#include "PhPcapPacket.hpp"

#include <algorithm>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

#include <pcap/dlt.h>

namespace {

constexpr uint16_t kEtherIpv4 = 0x0800;
constexpr uint16_t kEtherIpv6 = 0x86DD;
constexpr uint8_t kProtocolUdp = 17;

// How much of an unfinished datagram is kept. A capture that never finishes its
// fragments costs this and no more.
constexpr size_t kMaxHeldBytes = 16 * 1024 * 1024;
constexpr size_t kMaxHeldDatagrams = 256;
constexpr int64_t kFragmentLifetimeNs = 30'000'000'000; // capture time
constexpr size_t kMaxDatagramBytes = 65535;

uint16_t be16(const uint8_t *p) {
  return static_cast<uint16_t>((p[0] << 8) | p[1]);
}
uint32_t be32(const uint8_t *p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
         (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

bool isVlanTag(uint16_t type) {
  return type == 0x8100 || type == 0x88A8 || type == 0x9100;
}

// Where the IP header starts, or why there is none.
struct LinkResult {
  PhPcapParse failure = PhPcapParse::NotIp;
  size_t offset = 0;
  bool found = false;
};

LinkResult ipAt(size_t offset) { return {PhPcapParse::Datagram, offset, true}; }

LinkResult afterEtherType(const PhPcapFrame &frame, size_t offset,
                          uint16_t type) {
  while (isVlanTag(type)) {
    if (frame.captured < offset + 4)
      return {PhPcapParse::Truncated};
    type = be16(frame.data + offset + 2);
    offset += 4;
  }
  if (type != kEtherIpv4 && type != kEtherIpv6)
    return {PhPcapParse::NotIp};
  return ipAt(offset);
}

LinkResult findIp(const PhPcapFrame &frame) {
  switch (frame.linkType) {
  case DLT_EN10MB:
    if (frame.captured < 14)
      return {PhPcapParse::Truncated};
    return afterEtherType(frame, 14, be16(frame.data + 12));
  case DLT_NULL:
  case DLT_LOOP:
    // Four bytes of address family, in whichever order and numbering the
    // capturing computer had: the IP version nibble after them says the same.
    if (frame.captured < 4)
      return {PhPcapParse::Truncated};
    return ipAt(4);
  case DLT_RAW:
  case DLT_IPV4:
  case DLT_IPV6:
    return ipAt(0);
  case DLT_LINUX_SLL:
    if (frame.captured < 16)
      return {PhPcapParse::Truncated};
    return afterEtherType(frame, 16, be16(frame.data + 14));
  case DLT_LINUX_SLL2:
    if (frame.captured < 20)
      return {PhPcapParse::Truncated};
    return afterEtherType(frame, 20, be16(frame.data));
  default:
    return {PhPcapParse::NotIp};
  }
}

// One datagram's fragments so far.
struct Reassembly {
  int ipVersion = 0;
  std::array<uint8_t, 16> source{};
  std::array<uint8_t, 16> destination{};
  uint32_t id = 0;
  uint8_t protocol = 0;

  int64_t firstSeenNs = 0;
  std::vector<uint8_t> bytes;
  // What has arrived, as sorted [begin, end) ranges that do not touch.
  std::vector<std::pair<uint32_t, uint32_t>> ranges;
  std::optional<uint32_t> total; // known once the last fragment is in

  bool same(int version, const std::array<uint8_t, 16> &src,
            const std::array<uint8_t, 16> &dst, uint32_t identification,
            uint8_t proto) const {
    return ipVersion == version && id == identification && protocol == proto &&
           source == src && destination == dst;
  }

  bool complete() const {
    return total && ranges.size() == 1 && ranges[0].first == 0 &&
           ranges[0].second == *total;
  }

  // False when the fragment contradicts what is here. An exact repeat does not:
  // a capture can hold one frame twice.
  bool add(uint32_t offset, const uint8_t *data, uint32_t size, bool more) {
    const uint32_t end = offset + size;
    for (const auto &[begin, finish] : ranges) {
      if (offset >= begin && end <= finish)
        return true;
      if (offset < finish && begin < end)
        return false;
    }
    if (more) {
      if (total && end > *total)
        return false;
    } else {
      if ((total && *total != end) ||
          (!ranges.empty() && ranges.back().second > end))
        return false;
      total = end;
    }
    if (bytes.size() < end)
      bytes.resize(end);
    if (size > 0)
      std::memcpy(bytes.data() + offset, data, size);

    auto at = std::lower_bound(ranges.begin(), ranges.end(),
                               std::pair<uint32_t, uint32_t>(offset, end));
    at = ranges.insert(at, {offset, end});
    if (at != ranges.begin() && std::prev(at)->second == at->first) {
      std::prev(at)->second = at->second;
      at = std::prev(ranges.erase(at));
    }
    if (std::next(at) != ranges.end() && at->second == std::next(at)->first) {
      at->second = std::next(at)->second;
      ranges.erase(std::next(at));
    }
    return true;
  }
};

} // namespace

struct PhPcapDatagramParser::Impl {
  std::vector<Reassembly> held;
  std::vector<uint8_t> assembled;

  size_t heldBytes() const {
    size_t total = 0;
    for (const Reassembly &r : held)
      total += r.bytes.size();
    return total;
  }

  void expire(int64_t nowNs) {
    std::erase_if(held, [&](const Reassembly &r) {
      return nowNs - r.firstSeenNs > kFragmentLifetimeNs;
    });
  }

  // Oldest first, until `incoming` more would fit.
  void makeRoom(size_t incoming) {
    while (!held.empty() && (held.size() >= kMaxHeldDatagrams ||
                             heldBytes() + incoming > kMaxHeldBytes))
      held.erase(held.begin());
  }

  // What a fragment makes of its datagram: Datagram when it finished it, with
  // the IP payload in `assembled`.
  PhPcapParse fragment(int64_t timeNs, int version,
                       const std::array<uint8_t, 16> &source,
                       const std::array<uint8_t, 16> &destination, uint32_t id,
                       uint8_t protocol, uint32_t offset, const uint8_t *data,
                       size_t size, bool more) {
    if (offset + size > kMaxDatagramBytes)
      return PhPcapParse::Malformed;
    // All but the last come in multiples of eight: the offset field counts
    // them.
    if (more && (size == 0 || size % 8 != 0))
      return PhPcapParse::Malformed;

    expire(timeNs);
    auto entry = std::find_if(held.begin(), held.end(), [&](const auto &r) {
      return r.same(version, source, destination, id, protocol);
    });
    if (entry == held.end()) {
      makeRoom(offset + size);
      Reassembly fresh;
      fresh.ipVersion = version;
      fresh.source = source;
      fresh.destination = destination;
      fresh.id = id;
      fresh.protocol = protocol;
      fresh.firstSeenNs = timeNs;
      held.push_back(std::move(fresh));
      entry = std::prev(held.end());
    }
    if (!entry->add(offset, data, static_cast<uint32_t>(size), more)) {
      held.erase(entry);
      return PhPcapParse::Malformed;
    }
    if (!entry->complete()) {
      if (heldBytes() > kMaxHeldBytes)
        held.erase(entry);
      return PhPcapParse::Pending;
    }
    assembled = std::move(entry->bytes);
    assembled.resize(*entry->total);
    held.erase(entry);
    return PhPcapParse::Datagram;
  }
};

namespace {

// Past IPv6's extension headers to what they carry. On return `data` is at the
// upper layer's first byte, and `protocol` says which that is.
PhPcapParse skipExtensions(uint8_t &protocol, const uint8_t *&data,
                           size_t &size) {
  while (protocol == 0 || protocol == 43 || protocol == 60) {
    if (size < 2)
      return PhPcapParse::Truncated;
    const size_t length = (size_t(data[1]) + 1) * 8;
    if (size < length)
      return PhPcapParse::Truncated;
    protocol = data[0];
    data += length;
    size -= length;
  }
  return PhPcapParse::Datagram;
}

PhPcapParse readUdp(const uint8_t *data, size_t size, PhPcapDatagram &out) {
  if (size < 8)
    return PhPcapParse::Truncated;
  const size_t length = be16(data + 4);
  if (length < 8)
    return PhPcapParse::Malformed;
  if (length > size)
    return PhPcapParse::Truncated;
  out.sourcePort = be16(data);
  out.destinationPort = be16(data + 2);
  out.payload = data + 8;
  out.size = length - 8;
  return PhPcapParse::Datagram;
}

} // namespace

PhPcapParse phPcapLocate(const PhPcapFrame &frame, PhPcapLocation &out) {
  const LinkResult link = findIp(frame);
  if (!link.found)
    return link.failure;
  if (frame.captured <= link.offset)
    return PhPcapParse::Truncated;

  const uint8_t *ip = frame.data + link.offset;
  const size_t available = frame.captured - link.offset;
  out = PhPcapLocation{};
  out.ip = link.offset;
  out.ipVersion = ip[0] >> 4;

  if (out.ipVersion == 4) {
    if (available < 20)
      return PhPcapParse::Truncated;
    const size_t header = size_t(ip[0] & 0x0f) * 4;
    if (header < 20)
      return PhPcapParse::Malformed;
    if (available < header)
      return PhPcapParse::Truncated;
    if (ip[9] != kProtocolUdp)
      return PhPcapParse::NotUdp;
    size_t total = be16(ip + 2);
    if (total == 0) // see parse()
      total = available;
    if (total < header)
      return PhPcapParse::Malformed;
    if (total > available)
      return PhPcapParse::Truncated;
    const uint16_t fragmentField = be16(ip + 6);
    const uint32_t offset = uint32_t(fragmentField & 0x1fff) * 8;
    out.ipEnd = out.ip + total;
    out.upper = out.ip + header;
    out.fragment = (fragmentField & 0x2000) != 0 || offset != 0;
    out.first = offset == 0;
    return PhPcapParse::Datagram;
  }

  if (out.ipVersion == 6) {
    if (available < 40)
      return PhPcapParse::Truncated;
    const size_t payloadLength = be16(ip + 4);
    size_t size = payloadLength == 0 ? available - 40 : payloadLength;
    const bool cutShort = size > available - 40;
    if (cutShort)
      size = available - 40;
    uint8_t protocol = ip[6];
    const uint8_t *data = ip + 40;
    PhPcapParse skipped = skipExtensions(protocol, data, size);
    if (skipped != PhPcapParse::Datagram)
      return skipped;
    if (protocol == 44) {
      if (size < 8)
        return PhPcapParse::Truncated;
      protocol = data[0];
      const uint16_t fragmentField = be16(data + 2);
      const uint32_t offset = fragmentField & 0xfff8u;
      out.fragment = (fragmentField & 1) != 0 || offset != 0;
      out.first = offset == 0;
      data += 8;
      size -= 8;
      // A later piece starts in the middle of whatever follows, so its bytes
      // are not headers. UDP it says, or it cannot be told.
      if (out.first) {
        skipped = skipExtensions(protocol, data, size);
        if (skipped != PhPcapParse::Datagram)
          return skipped;
      }
    }
    if (protocol != kProtocolUdp)
      return PhPcapParse::NotUdp;
    if (cutShort)
      return PhPcapParse::Truncated;
    out.upper = size_t(data - frame.data);
    out.ipEnd = out.upper + size;
    return PhPcapParse::Datagram;
  }

  return PhPcapParse::Malformed;
}

PhPcapDatagramParser::PhPcapDatagramParser()
    : _impl(std::make_unique<Impl>()) {}
PhPcapDatagramParser::~PhPcapDatagramParser() = default;

void PhPcapDatagramParser::reset() {
  _impl->held.clear();
  _impl->assembled.clear();
}

PhPcapParse PhPcapDatagramParser::parse(const PhPcapFrame &frame,
                                        PhPcapDatagram &out) {
  const LinkResult link = findIp(frame);
  if (!link.found)
    return link.failure;
  if (frame.captured <= link.offset)
    return PhPcapParse::Truncated;

  const uint8_t *ip = frame.data + link.offset;
  const size_t available = frame.captured - link.offset;
  const int version = ip[0] >> 4;
  out = PhPcapDatagram{};
  out.ipVersion = version;

  if (version == 4) {
    if (available < 20)
      return PhPcapParse::Truncated;
    const size_t header = size_t(ip[0] & 0x0f) * 4;
    if (header < 20)
      return PhPcapParse::Malformed;
    if (available < header)
      return PhPcapParse::Truncated;
    const uint8_t protocol = ip[9];
    if (protocol != kProtocolUdp)
      return PhPcapParse::NotUdp;

    // Zero is a segment the network card has yet to split, captured on its way
    // out: all of it is what there is. Otherwise the length also leaves out the
    // padding Ethernet adds to a short frame.
    size_t total = be16(ip + 2);
    if (total == 0)
      total = available;
    if (total < header)
      return PhPcapParse::Malformed;
    if (total > available)
      return PhPcapParse::Truncated;

    std::memcpy(out.source.data(), ip + 12, 4);
    std::memcpy(out.destination.data(), ip + 16, 4);

    const uint16_t fragmentField = be16(ip + 6);
    const bool more = (fragmentField & 0x2000) != 0;
    const uint32_t offset = uint32_t(fragmentField & 0x1fff) * 8;
    if (!more && offset == 0)
      return readUdp(ip + header, total - header, out);

    const PhPcapParse result = _impl->fragment(
        frame.timeNs, 4, out.source, out.destination, be16(ip + 4), protocol,
        offset, ip + header, total - header, more);
    if (result != PhPcapParse::Datagram)
      return result;
    return readUdp(_impl->assembled.data(), _impl->assembled.size(), out);
  }

  if (version == 6) {
    if (available < 40)
      return PhPcapParse::Truncated;
    // Zero, again, is a segment not split yet (or a jumbogram).
    const size_t payloadLength = be16(ip + 4);
    size_t size = payloadLength == 0 ? available - 40 : payloadLength;
    uint8_t protocol = ip[6];
    const uint8_t *data = ip + 40;
    std::memcpy(out.source.data(), ip + 8, 16);
    std::memcpy(out.destination.data(), ip + 24, 16);

    const bool cutShort = size > available - 40;
    if (cutShort)
      size = available - 40;

    PhPcapParse skipped = skipExtensions(protocol, data, size);
    if (skipped != PhPcapParse::Datagram)
      return skipped;

    if (protocol == 44) {
      if (size < 8)
        return PhPcapParse::Truncated;
      const uint8_t next = data[0];
      const uint16_t fragmentField = be16(data + 2);
      const uint32_t offset = fragmentField & 0xfff8u;
      const bool more = (fragmentField & 1) != 0;
      const uint32_t id = be32(data + 4);
      data += 8;
      size -= 8;

      if (offset != 0 || more) {
        // The next header may be more extensions, read once it is whole.
        if (next != kProtocolUdp && next != 0 && next != 43 && next != 60)
          return PhPcapParse::NotUdp;
        if (cutShort)
          return PhPcapParse::Truncated;
        const PhPcapParse result =
            _impl->fragment(frame.timeNs, 6, out.source, out.destination, id,
                            next, offset, data, size, more);
        if (result != PhPcapParse::Datagram)
          return result;
        uint8_t inner = next;
        const uint8_t *whole = _impl->assembled.data();
        size_t wholeSize = _impl->assembled.size();
        skipped = skipExtensions(inner, whole, wholeSize);
        if (skipped != PhPcapParse::Datagram)
          return skipped;
        if (inner != kProtocolUdp)
          return PhPcapParse::NotUdp;
        return readUdp(whole, wholeSize, out);
      }
      // Fragment header and no fragmenting: an "atomic" fragment.
      protocol = next;
      skipped = skipExtensions(protocol, data, size);
      if (skipped != PhPcapParse::Datagram)
        return skipped;
    }

    if (protocol != kProtocolUdp)
      return PhPcapParse::NotUdp;
    if (cutShort)
      return PhPcapParse::Truncated;
    return readUdp(data, size, out);
  }

  return PhPcapParse::Malformed;
}
