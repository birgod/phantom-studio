#pragma once

#include <network/PhIpAddress.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

// DMX over a network, as bytes: Art-Net 4 (ArtDmx) and sACN (ANSI E1.31-2018).
// Both carry a universe -- 512 channels of 0 to 255 -- in a datagram.

inline constexpr int kPhDmxChannels = 512;
using PhDmxUniverse = std::array<uint8_t, kPhDmxChannels>;
// Universes by their number.
using PhDmxLevels = std::map<int, PhDmxUniverse>;

enum class PhDmxProtocol : uint8_t { ArtNet, Sacn };

inline constexpr uint16_t kPhSacnPort = 5568;
// Where a source lists its universes.
inline constexpr int kPhSacnDiscoveryUniverse = 64214;

// The universe numbers a protocol has: Art-Net's port addresses, 0 to 32767
// (net, sub-net and universe in one number), and sACN's 1 to 63999.
int phDmxFirstUniverse(PhDmxProtocol protocol);
int phDmxLastUniverse(PhDmxProtocol protocol);

// `sequence` counts 1 to 255 and round, so a receiver can drop one that was
// overtaken.
std::string phArtDmxPacket(int universe, uint8_t sequence,
                           const PhDmxUniverse &levels);

// Who sends. Two sources of one universe are told apart by `id`; the one with
// the higher priority wins.
struct PhSacnSource {
  std::array<uint8_t, 16> id{};
  std::string name; // UTF-8, cut to 63 bytes
  int priority = 100;
};

// `last` says that the source stops sending this universe, so receivers need
// not wait out its silence.
std::string phSacnDataPacket(const PhSacnSource &source, int universe,
                             uint8_t sequence, const PhDmxUniverse &levels,
                             bool last = false);
// The universes a source sends, in as many packets as they need.
std::vector<std::string>
phSacnDiscoveryPackets(const PhSacnSource &source,
                       const std::vector<int> &universes);
// The group a universe is multicast to: 239.255.<high byte>.<low byte>.
PhIpAddress phSacnMulticastAddress(int universe);
