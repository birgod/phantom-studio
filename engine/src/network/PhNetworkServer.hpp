#pragma once

#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhSocket.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

// A page to open in the person's browser: a sign-in.
struct PH_API PhOpenUrlRequest {
  std::string url;
  // For the person: what it is for ("Sign in to Google for 'Lobby mail'").
  std::string reason;
};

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
  // Has a subscription's port also receive what is sent to a multicast group,
  // until it is unsubscribed (PhUdpSocket::joinMulticast; any number of
  // groups). The port's other subscribers hear it too, so each looks at what a
  // datagram says it is. False when the group cannot be joined.
  bool joinUdpMulticast(UdpSubscription subscription, const PhIpAddress &group,
                        const PhIpAddress &local = {});

  // Asks the front end to open `url` in the person's browser (the editor
  // does); with nobody listening, it is logged for a person to open. Any
  // thread: heard on the main thread.
  void requestOpenUrl(std::string url, std::string reason);
  PhSignal<PhOpenUrlRequest> &openUrlRequested();

private:
  void drainUdp(uint16_t port);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
