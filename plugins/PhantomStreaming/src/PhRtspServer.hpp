#pragma once

#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

class PhRtspStream;
class PhTcpListener;
class PhTcpSocket;

// An RTSP server (RFC 2326) for live streams: OPTIONS, DESCRIBE, SETUP (TCP
// interleaved or UDP unicast), PLAY, TEARDOWN and GET_PARAMETER keepalives.
// One per port, shared by every stream that names it; rtsp://host:port/<name>.
class PhRtspServer {
public:
  static std::shared_ptr<PhRtspServer> acquire(uint16_t port,
                                               std::string *error = nullptr);
  ~PhRtspServer();

  void publish(const std::string &name,
               const std::shared_ptr<PhRtspStream> &stream);
  void unpublish(const std::string &name, const PhRtspStream *stream);
  uint16_t port() const { return _port; }

private:
  explicit PhRtspServer(uint16_t port);
  bool start(std::string *error);
  void acceptLoop();
  void serve(std::shared_ptr<PhTcpSocket> socket);
  std::shared_ptr<PhRtspStream> find(const std::string &name);

  uint16_t _port = 0;
  std::unique_ptr<PhTcpListener> _listener;
  std::thread _acceptThread;
  bool _stopping = false;

  std::mutex _mutex;
  std::map<std::string, std::weak_ptr<PhRtspStream>> _streams;
  struct Client {
    std::shared_ptr<PhTcpSocket> socket;
    std::thread thread;
    bool done = false;
  };
  std::list<Client> _clients;
};
