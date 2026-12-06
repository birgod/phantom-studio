#pragma once

#include "network/PhEndpoint.hpp"
#include "network/PhSocket.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>

// A connected TCP stream socket.
class PH_API PhTcpSocket : public PhSocket {
public:
  PhTcpSocket();

  // Connect to a remote endpoint. In non-blocking mode a return of true with
  // lastError() == WouldBlock means the connection is still in progress.
  bool connect(const PhEndpoint &endpoint);
  // A connection begun without waiting, the socket non-blocking from here on:
  // once waitWritable(), finishConnect() tells whether it was made. So a
  // connect can be given up on (a timeout, a stop) at any time.
  bool startConnect(const PhEndpoint &endpoint);
  bool finishConnect();

  // Returns bytes transferred, 0 on orderly close (receive), or -1 on error
  // (inspect lastError(); WouldBlock is non-fatal in non-blocking mode).
  long send(const void *data, size_t size);
  long receive(void *buffer, size_t size);

  // Blocking helper that sends the whole buffer. Returns false on error.
  bool sendAll(const void *data, size_t size);

  PhEndpoint localEndpoint() const;
  PhEndpoint remoteEndpoint() const;

private:
  bool createFor(PhIpAddress::Family family);
};
