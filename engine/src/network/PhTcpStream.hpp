#pragma once

#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <string>

class PhNetworkServer;
class PhTcpSocket;

// A connected, newline-framed TCP session watched via PhNetworkServer. Each
// complete '\n'-terminated line is delivered to a callback (on the network
// thread); sendLine() appends the delimiter. stop() is safe even while a
// readable callback may be in flight (guarded by an internal mutex + null
// check).
class PH_API PhTcpStream {
public:
  using LineCallback = std::function<void(const std::string &line)>;

  PhTcpStream();
  ~PhTcpStream();

  PhTcpStream(const PhTcpStream &) = delete;
  PhTcpStream &operator=(const PhTcpStream &) = delete;

  // Adopt a connected socket and start delivering lines. Replaces any current
  // session.
  void start(PhNetworkServer *server, std::unique_ptr<PhTcpSocket> socket,
             LineCallback onLine);
  void stop();
  bool isOpen() const;

  bool sendLine(const std::string &line);

private:
  void onReadable();

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
