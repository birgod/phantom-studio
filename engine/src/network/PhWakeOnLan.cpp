#include "network/PhWakeOnLan.hpp"

#include "network/PhEndpoint.hpp"
#include "network/PhUdpSocket.hpp"

#include <algorithm>

namespace {

// UDP may lose one, and nothing answers.
constexpr int kTimes = 3;

int hexDigit(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

bool sendFrom(PhUdpSocket &socket, const std::vector<uint8_t> &packet,
              const PhEndpoint &to) {
  // Refused without it when `to` is a broadcast address.
  if (!socket.setBroadcast(true))
    return false;
  bool sent = false;
  for (int i = 0; i < kTimes; ++i)
    if (socket.sendTo(packet.data(), packet.size(), to) ==
        static_cast<long>(packet.size()))
      sent = true;
  return sent;
}

} // namespace

std::optional<PhWakeOnLan::Mac> PhWakeOnLan::parseMac(std::string_view text) {
  while (!text.empty() && text.front() == ' ')
    text.remove_prefix(1);
  while (!text.empty() && text.back() == ' ')
    text.remove_suffix(1);

  // Digits to a group, by the separator it is written with.
  char separator = 0;
  size_t group = 12;
  if (text.size() == 17) {
    separator = text[2];
    group = 2;
    if (separator != ':' && separator != '-')
      return std::nullopt;
  } else if (text.size() == 14) {
    separator = '.';
    group = 4;
  } else if (text.size() != 12) {
    return std::nullopt;
  }

  Mac mac{};
  size_t digits = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if (separator && i % (group + 1) == group) {
      if (text[i] != separator)
        return std::nullopt;
      continue;
    }
    const int digit = hexDigit(text[i]);
    if (digit < 0)
      return std::nullopt;
    mac[digits / 2] = static_cast<uint8_t>(mac[digits / 2] << 4 | digit);
    ++digits;
  }
  return mac;
}

std::vector<uint8_t> PhWakeOnLan::packet(const Mac &mac) {
  std::vector<uint8_t> packet(6, 0xff);
  packet.reserve(6 + 16 * mac.size());
  for (int i = 0; i < 16; ++i)
    packet.insert(packet.end(), mac.begin(), mac.end());
  return packet;
}

std::string PhWakeOnLan::send(const Mac &mac, const PhIpAddress &address,
                              uint16_t port) {
  PhUdpSocket socket;
  if (!socket.open(address.family()) ||
      !sendFrom(socket, packet(mac), PhEndpoint(address, port)))
    return "cannot send to " + address.toString();
  return {};
}

std::string PhWakeOnLan::broadcast(const Mac &mac, uint16_t port) {
  const std::vector<uint8_t> bytes = packet(mac);
  const PhEndpoint everybody(*PhIpAddress::fromString("255.255.255.255"), port);
  bool sent = false;
  // The system sends a broadcast out on one network, the one the socket is
  // bound to; left to itself, that may be a virtual machine's.
  for (const PhIpAddress &local : PhUdpSocket::multicastInterfaces()) {
    PhUdpSocket socket;
    if (socket.bind(PhEndpoint(local, 0)) && sendFrom(socket, bytes, everybody))
      sent = true;
  }
  return sent ? std::string() : "this computer is on no network";
}
