#pragma once

#include "reflection/PhApi.hpp"

#include <string>

// Message-oriented, transport-agnostic channel for JSON-RPC frames. Each call
// carries exactly one complete message. Concrete transports (stdio, in-memory,
// and later HTTP/WebSocket) implement this so the protocol layer stays neutral.
class PH_API PhRpcTransport {
public:
  virtual ~PhRpcTransport() = default;

  virtual bool send(const std::string &message) = 0;
  // Blocking receive of one message. Returns false on close or error.
  virtual bool receive(std::string &message) = 0;
  virtual void close() = 0;
};
