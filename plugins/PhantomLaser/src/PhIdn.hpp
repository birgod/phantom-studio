#pragma once

#include "PhLaserLink.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The ILDA Digital Network, as ILDA describes it (IDN-Stream revision 002 and
// the IDN-Hello draft of 2022-03-27, https://www.ilda.com/technical.htm):
// messages over UDP, big endian. The beam's way goes out as it is to be drawn,
// a few milliseconds at a time; a projector that hears nothing for a second
// goes dark.
namespace PhIdn {

inline constexpr uint16_t Port = 7255;

enum class Command : uint8_t {
  ScanRequest = 0x10,
  ScanResponse = 0x11,
  Message = 0x40,
  MessageAcknowledged = 0x41, // it answers whether it took it
  Close = 0x44,
  Abort = 0x46,
  Acknowledge = 0x47,
};
std::string packet(Command command, uint16_t sequence,
                   std::string_view content = {});

struct Unit {
  std::string name;
  bool malfunction = false;
  bool offline = false;
  bool excluded = false; // of the client groups, this one
  bool occupied = false;
  bool realtime = false;
};
// Of a whole packet.
std::optional<Unit> readUnit(std::string_view bytes);
// What came of a message: 0 is that it was taken.
std::optional<uint8_t> readResult(std::string_view bytes);

// A piece of the way: at least 20 points and `duration` microseconds long. With
// `opens` it says what the projector and the points are, which it has to know
// first, and again now and then. `service` 0 is the unit's own choice.
std::string wave(uint32_t timestamp, uint32_t duration,
                 const std::vector<PhLaserPoint> &points, bool opens,
                 uint8_t service);

inline constexpr size_t LeastPoints = 20;
// What fits in one datagram of an Ethernet.
inline constexpr size_t MostPoints = 200;

// Null with the reason in `why`. Whether anything is there shows later.
std::unique_ptr<PhLaserLink> open(const PhEndpoint &to, uint8_t service,
                                  std::string &why);
// Asks all networks of this computer.
std::unique_ptr<PhLaserSearch> search(uint16_t port, std::string &why);

} // namespace PhIdn
