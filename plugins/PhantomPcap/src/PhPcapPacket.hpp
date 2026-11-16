#pragma once

#include "PhPcapFrame.hpp"

#include <array>
#include <cstdint>
#include <memory>

// What comes out of a frame, or several: a UDP datagram.
struct PhPcapDatagram {
  int ipVersion = 0; // 4 or 6
  // Network order; an IPv4 address takes the first four bytes.
  std::array<uint8_t, 16> source{};
  std::array<uint8_t, 16> destination{};
  uint16_t sourcePort = 0;
  uint16_t destinationPort = 0;
  const uint8_t *payload = nullptr; // good until the next parse()
  size_t size = 0;
};

enum class PhPcapParse {
  Datagram,  // `out` is filled
  Pending,   // a fragment, kept until the rest of its datagram arrives
  NotUdp,    // IP carrying something else
  NotIp,     // no IP in it, or a link layer not read here
  Truncated, // the capture cut it short of its own length
  Malformed, // its headers contradict themselves
};

// Where a frame's UDP is, for changing it in place. Offsets into the frame.
struct PhPcapLocation {
  size_t ip = 0;
  int ipVersion = 0;
  size_t ipEnd = 0; // where the IP packet stops: padding may follow
  size_t upper = 0; // past every header: the UDP header, or a fragment's bytes
  bool fragment = false; // a piece of a larger datagram
  bool first = true;     // the piece that starts it, with the UDP header
};

// Datagram when the frame holds UDP, or a piece of it. Otherwise what it is, as
// parse() says. Holds nothing from one frame to the next.
PhPcapParse phPcapLocate(const PhPcapFrame &frame, PhPcapLocation &out);

// Finds the UDP datagrams in a capture's frames: through Ethernet (VLAN tags
// included), the loopback headers, Linux cooked captures and raw IP, then IPv4
// or IPv6, putting fragments back together.
//
// A capture is a file from anywhere, so every length in it is checked before it
// is believed, and what fragments may hold is bounded. Checksums are not looked
// at: a frame captured on its way out of this computer usually has none yet,
// because the network card fills them in.
class PhPcapDatagramParser {
public:
  PhPcapDatagramParser();
  ~PhPcapDatagramParser();

  PhPcapParse parse(const PhPcapFrame &frame, PhPcapDatagram &out);

  // Forget the fragments held: the capture jumped, and what follows belongs to
  // no datagram they began.
  void reset();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
