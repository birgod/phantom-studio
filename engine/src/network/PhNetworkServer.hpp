#pragma once

#include "PhApi.hpp"
#include "PhSocket.hpp"
#include "PhSubsystem.hpp"
#include <cstdint>
#include <functional>
#include <memory>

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

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
