#pragma once

#include "network/PhIpAddress.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Wake-on-LAN: a computer that is off or asleep with its network card listening
// comes on by a "magic packet", its hardware (MAC) address sixteen times over.
// Nothing answers: that a packet went out is all there is to know. The computer
// has to have it turned on, in its firmware and in its network card's settings,
// and to be on the cable.
class PH_API PhWakeOnLan {
public:
  using Mac = std::array<uint8_t, 6>;
  static constexpr uint16_t kPort = 9;

  // "aa:bb:cc:dd:ee:ff", "AA-BB-CC-DD-EE-FF", "aabb.ccdd.eeff" or bare digits.
  static std::optional<Mac> parseMac(std::string_view text);
  static std::vector<uint8_t> packet(const Mac &mac);

  // To `address`: a network's broadcast address, or one computer's whose router
  // passes it on. Empty, else what went wrong.
  static std::string send(const Mac &mac, const PhIpAddress &address,
                          uint16_t port = kPort);
  // To everybody on every IPv4 network this computer is on.
  static std::string broadcast(const Mac &mac, uint16_t port = kPort);
};
