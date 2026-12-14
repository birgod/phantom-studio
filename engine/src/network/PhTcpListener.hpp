#pragma once

#include "network/PhEndpoint.hpp"
#include "network/PhSocket.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhTcpSocket;

// A listening TCP socket that accepts incoming connections.
class PH_API PhTcpListener : public PhSocket {
public:
  PhTcpListener();

  bool listen(const PhEndpoint &endpoint, int backlog = 16);

  // Accept one pending connection. Returns null when none are pending
  // (non-blocking) or on error.
  std::unique_ptr<PhTcpSocket> accept();

  // Wakes an accept() blocked on another thread by connecting to the listener:
  // closing the socket does not wake it on Linux, and what shutting it down
  // does differs by OS. The woken accept() returns this connection, so the
  // loop checks its stop flag first. Call before close(): the port must still
  // be bound.
  void wake();

  PhEndpoint localEndpoint() const;
};
