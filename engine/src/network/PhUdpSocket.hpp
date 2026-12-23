#pragma once

#include "network/PhEndpoint.hpp"
#include "network/PhSocket.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <vector>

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
  // How much may arrive before it is read; what does not fit is lost. The
  // system may give less than asked for (Linux: net.core.rmem_max).
  bool setReceiveBuffer(int bytes);

  // Which of this computer's networks multicast datagrams leave by, named by
  // its IPv4 address there. Unset, the system's routes choose: one network,
  // whatever a computer with several was meant to use.
  bool setMulticastInterface(const PhIpAddress &local);

  // How many routers a multicast datagram may pass, from 1 (none) to 255.
  bool setMulticastHops(int hops);
  // This computer's IPv4 address on each of its networks that multicast can be
  // sent to; without the loopback.
  static std::vector<PhIpAddress> multicastInterfaces();

  // Receives what is sent to an IPv4 multicast group, on the port it is bound
  // to, from the network this computer has the address `local` on. Without
  // `local` the system's routes choose the network; with no route there is
  // none, and it fails. ⚠️Linux gives a socket 20 groups at most.
  bool joinMulticast(const PhIpAddress &group, const PhIpAddress &local = {});
  bool leaveMulticast(const PhIpAddress &group, const PhIpAddress &local = {});

  // This computer's address on the network that `to` is reached by: what to
  // tell it to answer to. Invalid when it cannot be reached. Sends nothing.
  static PhIpAddress localAddressTo(const PhIpAddress &to);

  PhEndpoint localEndpoint() const;
};
