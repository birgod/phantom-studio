#pragma once

#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

class PhRtmpConnection;
class PhRtmpIngest;
class PhTcpListener;

// An RTMP server receiving published streams: one per port, shared by every
// input that names it. A publish is matched to an input by its stream key;
// keys nothing listens for are refused (NetStream.Publish.BadName).
class PhRtmpServer {
public:
  static std::shared_ptr<PhRtmpServer> acquire(uint16_t port,
                                               std::string *error = nullptr);
  ~PhRtmpServer();

  void publish(const std::string &key,
               const std::shared_ptr<PhRtmpIngest> &ingest);
  void unpublish(const std::string &key, const PhRtmpIngest *ingest);
  uint16_t port() const { return _port; }

private:
  explicit PhRtmpServer(uint16_t port);
  bool start(std::string *error);
  void acceptLoop();
  void serve(std::shared_ptr<PhRtmpConnection> connection);
  std::shared_ptr<PhRtmpIngest> find(const std::string &key);

  uint16_t _port = 0;
  std::unique_ptr<PhTcpListener> _listener;
  std::thread _acceptThread;
  bool _stopping = false;

  std::mutex _mutex;
  std::map<std::string, std::weak_ptr<PhRtmpIngest>> _ingests;
  struct Client {
    std::shared_ptr<PhRtmpConnection> connection;
    std::thread thread;
    bool done = false;
  };
  std::list<Client> _clients;
};
