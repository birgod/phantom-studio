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

  PhEndpoint localEndpoint() const;
};
