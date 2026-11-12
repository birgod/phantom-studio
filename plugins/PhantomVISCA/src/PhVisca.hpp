#pragma once

#include <cstdint>
#include <optional>
#include <string>

// VISCA as Sony's command lists define it (BRC-X400 / SRG-X400 v2.00, ILME-FR7
// v4.00): a packet from the controller is 8x ... FF, where x is the camera's
// address (1 to 7); one back is y0 ... FF, y being the address plus 8.
//
// Over IP each packet rides in a message with an 8-byte header, big endian:
//
//   payload type (2)  payload length (2)  sequence number (4)  payload
//
// on UDP port 52381. The address is fixed at 1 there, so packets are 81 ...
// and replies 90 ....
//
// Replies: an ACK y0 4z FF when a command is taken (z its socket), a
// completion y0 5z FF when it is done, the answer to an inquiry y0 50 ... FF,
// and errors y0 6z ee FF.

enum PhViscaPayloadType : uint16_t {
  kPhViscaCommand = 0x0100,
  kPhViscaInquiry = 0x0110,
  kPhViscaReply = 0x0111,
  kPhViscaDeviceSetting = 0x0120,
  kPhViscaControl = 0x0200,
  kPhViscaControlReply = 0x0201,
};

inline constexpr uint16_t kPhViscaPort = 52381;

struct PhViscaMessage {
  uint16_t type = 0;
  uint32_t sequence = 0;
  std::string payload;
};

std::string phViscaWrap(const PhViscaMessage &message);
// Null when `data` is not a whole message: too short, or a length that is not
// what follows.
std::optional<PhViscaMessage> phViscaUnwrap(const std::string &data);

// What a reply packet says.
struct PhViscaReply {
  enum class Kind { Ack, Completion, Answer, Error, Unknown };
  Kind kind = Kind::Unknown;
  int socket = 0;
  // An answer's data (between y0 50 and FF); an error's code.
  std::string data;
  int error = 0;
};
PhViscaReply phViscaReadReply(const std::string &packet);
// The error codes by name: "syntax error", "command not executable", ...
std::string phViscaErrorText(int code);

// A value spread over `count` bytes of four bits each, most significant first
// (0p 0q 0r 0s), and back. Signed values are two's complement in 4 * count
// bits.
std::string phViscaNibbles(uint32_t value, int count);
uint32_t phViscaFromNibbles(const std::string &bytes, size_t at, int count);
int32_t phViscaSigned(uint32_t value, int bits);

// The packets used here, for the camera at `address` (1 over IP).
namespace PhVisca {
std::string absolutePosition(int address, int panSpeed, int tiltSpeed,
                             int32_t pan, int32_t tilt);
// Pan -1 left, 1 right, 0 still; tilt -1 down, 1 up, 0 still.
std::string drive(int address, int panSpeed, int tiltSpeed, int panWay,
                  int tiltWay);
std::string zoomDirect(int address, uint32_t position);
std::string focusDirect(int address, uint32_t position);
std::string irisDirect(int address, uint32_t position);
std::string focusMode(int address, bool automatic);

std::string panTiltInquiry(int address);
std::string zoomInquiry(int address);
std::string focusInquiry(int address);
std::string irisInquiry(int address);
std::string focusModeInquiry(int address);
} // namespace PhVisca
