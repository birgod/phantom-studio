#pragma once

#include "core/PhSubsystem.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhSocket.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

// Engine subsystem for networking. Owns platform network init and a background
// poller that delivers socket-readiness callbacks, so UDP listeners and accept
// loops need not each spawn a thread. The HTTP/WebSocket/RPC classes work
// standalone; this is their engine-integrated lifecycle home.
class PH_API PhNetworkServer : public PhSubsystem {
public:
  // events use PhSocketPoller flags.
  using ReadyCallback = std::function<void(uint32_t events)>;

  PhNetworkServer();
  ~PhNetworkServer() override;

  bool initialize() override;
  void finalize() override;

  void watch(PhSocket::Handle handle, uint32_t events, ReadyCallback callback);
  void unwatch(PhSocket::Handle handle);

  // Shared UDP reception. The socket for a port is bound once and fanned out to
  // every subscriber, so multiple scenes can receive from the same port.
  // Returns 0 on bind failure. Callbacks run on the network thread and must be
  // short and must not call (un)subscribe.
  using DatagramCallback =
      std::function<void(const std::string &data, const PhEndpoint &from)>;
  using UdpSubscription = uint64_t;

  UdpSubscription subscribeUdp(uint16_t port, DatagramCallback callback);
  void unsubscribeUdp(UdpSubscription subscription);

private:
  void drainUdp(uint16_t port);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
