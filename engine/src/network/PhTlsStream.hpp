#pragma once

#include "network/PhSocket.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

class PhTcpSocket;

// A TCP connection that may speak TLS: from the start (wss://, IMAPS on 993,
// SMTPS on 465) or from a point in the talk on (STARTTLS). Blocking; each call
// gives up after its timeout, so a protocol client on its own thread needs no
// poller. Reads are buffered, for line protocols.
//
// A client verifies the server against this machine's certificate authorities
// (or `caFile`) and its host name by default.
class PH_API PhTlsStream {
public:
  struct ClientTls {
    bool verify = true;
    // PEM file of the authorities to trust instead of the system's.
    std::string caFile;
  };

  // A negative timeout waits for good.
  static constexpr std::chrono::milliseconds kForever{-1};

  PhTlsStream();
  ~PhTlsStream();
  PhTlsStream(PhTlsStream &&) noexcept;
  PhTlsStream &operator=(PhTlsStream &&) noexcept;

  // Plain TCP to `host` (a name or an address), each address it has in turn.
  bool connect(const std::string &host, uint16_t port,
               std::chrono::milliseconds timeout);
  // An accepted connection, for a server's side of the talk.
  void adopt(std::unique_ptr<PhTcpSocket> socket);

  // TLS from here on, as the client of the host connect() was given. What was
  // read before and not taken is dropped: a server's words from before TLS
  // are not trusted after it (STARTTLS injection).
  bool startClientTls(const ClientTls &tls, std::chrono::milliseconds timeout);
  // TLS from here on, as the server, with a PEM certificate and key.
  bool startServerTls(const std::string &certFile, const std::string &keyFile,
                      std::chrono::milliseconds timeout);
  bool isTls() const;
  bool isOpen() const;

  // Up to `size` bytes: what is buffered, else what arrives within
  // `timeout`. 0 when the peer closed, -1 on an error or the timeout
  // (timedOut()).
  long read(void *data, size_t size, std::chrono::milliseconds timeout);
  // Exactly `size` bytes, within `timeout` overall.
  bool readExact(void *data, size_t size, std::chrono::milliseconds timeout);
  // A line, without its CRLF (or LF). False past `maxLength`, on close, on an
  // error or the timeout.
  bool readLine(std::string &line, std::chrono::milliseconds timeout,
                size_t maxLength = 64 * 1024);
  // All of `data`, within `timeout` overall. One thread may write while
  // another reads.
  bool write(std::string_view data,
             std::chrono::milliseconds timeout = kForever);

  // From another thread: wakes a read, a write or a connect waiting there,
  // and every call fails until close().
  void shutdown();
  // Says goodbye (TLS close_notify) and lets the connection go.
  void close();

  // Why the last call failed, for a status: "certificate not trusted",
  // "timed out", "connection refused".
  std::string error() const;
  bool timedOut() const;
  PhSocket::Handle handle() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
