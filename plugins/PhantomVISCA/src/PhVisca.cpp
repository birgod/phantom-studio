#include "PhVisca.hpp"
#include <algorithm>
#include <format>

namespace {

char byte(int value) { return static_cast<char>(value & 0xFF); }

std::string header(int address) {
  return std::string(1, byte(0x80 | std::clamp(address, 1, 7)));
}

std::string packet(int address, std::initializer_list<int> body,
                   const std::string &more = {}) {
  std::string out = header(address);
  for (const int b : body)
    out.push_back(byte(b));
  out += more;
  out.push_back(byte(0xFF));
  return out;
}

} // namespace

std::string phViscaWrap(const PhViscaMessage &message) {
  std::string out;
  out.push_back(byte(message.type >> 8));
  out.push_back(byte(message.type));
  const auto length = static_cast<uint16_t>(message.payload.size());
  out.push_back(byte(length >> 8));
  out.push_back(byte(length));
  for (int shift = 24; shift >= 0; shift -= 8)
    out.push_back(byte(static_cast<int>(message.sequence >> shift)));
  out += message.payload;
  return out;
}

std::optional<PhViscaMessage> phViscaUnwrap(const std::string &data) {
  if (data.size() < 8)
    return std::nullopt;
  const auto *b = reinterpret_cast<const uint8_t *>(data.data());
  const size_t length = (static_cast<size_t>(b[2]) << 8) | b[3];
  if (data.size() != 8 + length)
    return std::nullopt;
  PhViscaMessage message;
  message.type = static_cast<uint16_t>((b[0] << 8) | b[1]);
  message.sequence = (static_cast<uint32_t>(b[4]) << 24) |
                     (static_cast<uint32_t>(b[5]) << 16) |
                     (static_cast<uint32_t>(b[6]) << 8) | b[7];
  message.payload = data.substr(8);
  return message;
}

PhViscaReply phViscaReadReply(const std::string &packet) {
  PhViscaReply reply;
  const auto *b = reinterpret_cast<const uint8_t *>(packet.data());
  if (packet.size() < 3 || (b[0] & 0xF0) < 0x90 ||
      b[packet.size() - 1] != 0xFF)
    return reply;
  const int kind = b[1] & 0xF0;
  reply.socket = b[1] & 0x0F;
  if (kind == 0x40) {
    reply.kind = PhViscaReply::Kind::Ack;
  } else if (kind == 0x50) {
    // An inquiry's answer comes on socket 0 and carries data; a command's
    // completion names the socket it ran on and carries none.
    reply.data = packet.substr(2, packet.size() - 3);
    reply.kind = reply.socket == 0 && !reply.data.empty()
                     ? PhViscaReply::Kind::Answer
                     : PhViscaReply::Kind::Completion;
  } else if (kind == 0x60) {
    reply.kind = PhViscaReply::Kind::Error;
    reply.error = packet.size() >= 4 ? b[2] : 0;
  }
  return reply;
}

std::string phViscaErrorText(int code) {
  switch (code) {
  case 0x01:
    return "message length error";
  case 0x02:
    return "syntax error";
  case 0x03:
    return "command buffer full";
  case 0x04:
    return "command cancelled";
  case 0x05:
    return "no socket";
  case 0x41:
    return "command not executable";
  default:
    return std::format("error {:02X}", code);
  }
}

std::string phViscaNibbles(uint32_t value, int count) {
  std::string out;
  for (int i = count - 1; i >= 0; --i)
    out.push_back(byte(static_cast<int>((value >> (4 * i)) & 0x0F)));
  return out;
}

uint32_t phViscaFromNibbles(const std::string &bytes, size_t at, int count) {
  uint32_t value = 0;
  for (int i = 0; i < count && at + i < bytes.size(); ++i)
    value = (value << 4) | (static_cast<uint8_t>(bytes[at + i]) & 0x0F);
  return value;
}

int32_t phViscaSigned(uint32_t value, int bits) {
  const uint32_t sign = 1u << (bits - 1);
  const uint32_t mask = bits >= 32 ? ~0u : (1u << bits) - 1;
  value &= mask;
  return value & sign ? static_cast<int32_t>(value) - static_cast<int32_t>(
                                                         mask) -
                            1
                      : static_cast<int32_t>(value);
}

namespace PhVisca {

std::string absolutePosition(int address, int panSpeed, int tiltSpeed,
                             int32_t pan, int32_t tilt) {
  return packet(address, {0x01, 0x06, 0x02, panSpeed, tiltSpeed},
                phViscaNibbles(static_cast<uint32_t>(pan), 4) +
                    phViscaNibbles(static_cast<uint32_t>(tilt), 4));
}

std::string drive(int address, int panSpeed, int tiltSpeed, int panWay,
                  int tiltWay) {
  const int p = panWay < 0 ? 0x01 : panWay > 0 ? 0x02 : 0x03;
  const int t = tiltWay > 0 ? 0x01 : tiltWay < 0 ? 0x02 : 0x03;
  return packet(address, {0x01, 0x06, 0x01, std::max(panSpeed, 1),
                          std::max(tiltSpeed, 1), p, t});
}

std::string zoomDirect(int address, uint32_t position) {
  return packet(address, {0x01, 0x04, 0x47}, phViscaNibbles(position, 4));
}

std::string focusDirect(int address, uint32_t position) {
  return packet(address, {0x01, 0x04, 0x48}, phViscaNibbles(position, 4));
}

std::string irisDirect(int address, uint32_t position) {
  return packet(address, {0x01, 0x04, 0x4B},
                phViscaNibbles(position & 0xFF, 4));
}

std::string focusMode(int address, bool automatic) {
  return packet(address, {0x01, 0x04, 0x38, automatic ? 0x02 : 0x03});
}

std::string panTiltInquiry(int address) {
  return packet(address, {0x09, 0x06, 0x12});
}
std::string zoomInquiry(int address) {
  return packet(address, {0x09, 0x04, 0x47});
}
std::string focusInquiry(int address) {
  return packet(address, {0x09, 0x04, 0x48});
}
std::string irisInquiry(int address) {
  return packet(address, {0x09, 0x04, 0x4B});
}
std::string focusModeInquiry(int address) {
  return packet(address, {0x09, 0x04, 0x38});
}

} // namespace PhVisca
