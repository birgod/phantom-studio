#pragma once

#include "network/PhSocket.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class PhTcpSocket;

// A WebSocket (RFC 6455) endpoint on PhTlsStream: ws://, and wss:// verified
// against this machine's certificate authorities unless told otherwise.
class PH_API PhWebSocket {
public:
  using Headers = std::vector<std::pair<std::string, std::string>>;

  struct Message {
    bool binary = false;
    std::string data;
  };

  PhWebSocket();
  ~PhWebSocket();

  PhWebSocket(const PhWebSocket &) = delete;
  PhWebSocket &operator=(const PhWebSocket &) = delete;
  PhWebSocket(PhWebSocket &&) noexcept;
  PhWebSocket &operator=(PhWebSocket &&) noexcept;

  // TLS options for wss:// (apply before connect()): whether to check the
  // server's certificate, and a PEM file of authorities to trust in place of
  // the system's.
  void setVerifyPeer(bool enable);
  void setCaCertPath(const std::string &path);

  // Client role: open a ws:// or wss:// URL and run the upgrade handshake.
  bool connect(const std::string &url, const Headers &headers = {});

  // Server role: adopt an accepted TCP socket and run the server-side handshake
  // (plain ws only). Used for embedded endpoints and testing.
  bool accept(std::unique_ptr<PhTcpSocket> socket);

  bool isConnected() const;

  bool sendText(const std::string &text);
  bool sendBinary(const void *data, size_t size);
  bool ping(const std::string &payload = {});

  // Receive one complete message (blocking). Control frames are handled
  // internally (pings are auto-ponged). Returns false on close or error.
  bool receive(Message &out);

  void close(uint16_t code = 1000, const std::string &reason = {});

  // Interrupt a blocking receive() from another thread (does not free state).
  void shutdown();

  // Why connect() or the last receive failed.
  std::string error() const;

  // Underlying socket handle, for PhSocketPoller integration.
  PhSocket::Handle handle() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
