#pragma once

#include <network/PhIpAddress.hpp>
#include "PhPcapFrame.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

// What to change in a frame on its way onto a network. Whatever is empty stays
// as recorded.
struct PhPcapRewriteRules {
  std::optional<std::array<uint8_t, 6>> destinationMac;
  std::optional<std::array<uint8_t, 6>> sourceMac;
  std::optional<PhIpAddress> destinationIp;
  std::optional<PhIpAddress> sourceIp;
  std::map<uint16_t, uint16_t> ports; // destination ports
};

enum class PhPcapRewrite {
  Send,         // `out` holds the frame to send
  NotUdp,       // only UDP goes onto a network from here
  Control,      // DHCP, which would answer other computers' questions for them
  WrongVersion, // an address was given of the other IP version
  Truncated,    // the capture did not keep all of it
  Malformed,
};

// The frame as it should go onto the wire, or why it should not.
//
// A frame played back to another machine has to survive that machine's checks.
// So the IPv4 header checksum and the UDP checksum are worked out again
// whatever else changes: a frame captured on its way out of a computer usually
// has none yet, since the network card fills them in, and a receiver drops it.
// The exceptions are IPv4's "no checksum", which stays that, and a fragment,
// whose UDP checksum covers bytes in other frames: it is carried along with
// what changed instead.
//
// A destination that is a group -- multicast, broadcast -- is left as it is,
// MAC and IP alike: a rule naming one machine is not for traffic meant for
// many, and changing half of it would leave a frame nothing accepts.
PhPcapRewrite phPcapRewrite(const PhPcapFrame &frame,
                            const PhPcapRewriteRules &rules,
                            std::vector<uint8_t> &out);

// "aa:bb:cc:dd:ee:ff", or with dashes.
std::optional<std::array<uint8_t, 6>> phPcapReadMac(const std::string &text);

// "2368=12368, 2369=12369". What cannot be read is said in `problem`, the first
// of it, and left out.
std::map<uint16_t, uint16_t> phPcapReadPortMap(const std::string &text,
                                               std::string &problem);

// "9000, 6454": each once, whatever the order or the repeats. What cannot be
// read is said in `problem`, the first of it, and left out.
std::set<uint16_t> phPcapReadPortList(const std::string &text,
                                      std::string &problem);

// The Internet checksum, in two steps so it can run across several pieces: all
// but the last of them an even length. Start from zero.
uint32_t phPcapChecksumAdd(uint32_t sum, const uint8_t *data, size_t size);
uint16_t phPcapChecksumFinish(uint32_t sum);
