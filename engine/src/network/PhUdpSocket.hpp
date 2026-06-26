#pragma once

#include "PhApi.hpp"
#include "PhEndpoint.hpp"
#include "PhSocket.hpp"
#include <cstddef>

// A connectionless UDP datagram socket.
class PH_API PhUdpSocket : public PhSocket {
public:
  PhUdpSocket();

  // Open without binding (send-only). Family selects IPv4/IPv6.
  bool open(PhIpAddress::Family family = PhIpAddress::Family::IPv4);
  bool bind(const PhEndpoint &endpoint);

  long sendTo(const void *data, size_t size, const PhEndpoint &to);
  long receiveFrom(void *buffer, size_t size, PhEndpoint &from);

  bool setBroadcast(bool enable);

  PhEndpoint localEndpoint() const;
};
