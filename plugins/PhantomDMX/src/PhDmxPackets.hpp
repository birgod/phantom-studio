#pragma once

#include <network/PhIpAddress.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

// DMX over a network, as bytes: Art-Net 4 (ArtDmx) and sACN (ANSI E1.31-2018).
// Both carry a universe -- 512 channels of 0 to 255 -- in a datagram.

inline constexpr int kPhDmxChannels = 512;
using PhDmxUniverse = std::array<uint8_t, kPhDmxChannels>;
// Universes by their number.
using PhDmxLevels = std::map<int, PhDmxUniverse>;

// How the levels go: in a datagram, or over USB to an interface that has a DMX
// socket (PhDmxUsbPro.hpp).
enum class PhDmxProtocol : uint8_t { ArtNet, Sacn, UsbPro };
const char *phDmxNameOf(PhDmxProtocol protocol);

inline constexpr uint16_t kPhSacnPort = 5568;
// Where a source lists its universes.
inline constexpr int kPhSacnDiscoveryUniverse = 64214;

// The universe numbers a protocol has: Art-Net's port addresses, 0 to 32767
// (net, sub-net and universe in one number), and sACN's 1 to 63999. Over USB a
// number is only a name: either's will do.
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

// ── Received ───────────────────────────────────────────────────────────────

// A universe's levels as one source sent them.
struct PhDmxPacket {
  std::string source; // who: sACN's id; Art-Net has none, so its address
  std::string name;   // as it calls itself; Art-Net does not say
  int universe = 0;
  int priority = 100; // sACN's; one for all with Art-Net
  int sequence = -1;  // -1: not counted
  bool last = false;  // the source stops sending this universe
  int count = 0;      // how many channels it sent, from the first on
  PhDmxUniverse levels{};
};
// Nothing when it is another kind of packet, malformed, or not levels to be
// shown: another start code, or a preview.
std::optional<PhDmxPacket> phArtDmxRead(const std::string &packet);
std::optional<PhDmxPacket> phSacnRead(const std::string &packet);

// Whether it is the question who is there (ArtPoll), which consoles ask before
// they send to anyone.
bool phIsArtPoll(const std::string &packet);
// The answer: this computer, at `address`, takes these universes. In as many
// packets as they need, four of one sub-net at most in each.
std::vector<std::string>
phArtPollReplyPackets(const PhIpAddress &address, const std::string &name,
                      const std::vector<int> &universes);

// "1-4, 7" as numbers, in order and once each. Empty with `why` when it is not
// that, or has a universe the protocol does not. Over USB there is one.
std::vector<int> phDmxReadUniverses(const std::string &text,
                                    PhDmxProtocol protocol, std::string &why);
