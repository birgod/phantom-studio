#pragma once

#include "network/PhEndpoint.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class PhHttpSseSink;

// A threaded HTTP/HTTPS server. Routes are registered before start(); the
// listen loop runs on a background thread. Backed by cpp-httplib.
class PH_API PhHttpServer {
public:
  struct Request {
    std::string method;
    std::string path;
    std::string body;
    std::unordered_map<std::string, std::string> headers;
    std::unordered_map<std::string, std::string> params; // query parameters

    // Case-insensitive, as HTTP header names are.
    PH_API std::string header(const std::string &key) const;
    PH_API std::string param(const std::string &key) const;
  };

  struct Reply {
    int status = 200;
    std::string body;
    std::string contentType = "text/plain";
    // More headers: a 401's WWW-Authenticate, a Location.
    std::vector<std::pair<std::string, std::string>> headers;

    PH_API void set(int status, std::string body,
                    std::string contentType = "text/plain");
  };

  using Handler = std::function<void(const Request &, Reply &)>;
  using SseHandler = std::function<void(PhHttpSseSink &)>;
  // Writes the next bytes of a streamed response; false once the client has
  // gone or the server is stopping. Zero bytes only asks whether to go on.
  using StreamWriter = std::function<bool(const char *, size_t)>;
  using StreamHandler = std::function<void(const Request &, StreamWriter &)>;

  PhHttpServer();
  ~PhHttpServer();

  PhHttpServer(const PhHttpServer &) = delete;
  PhHttpServer &operator=(const PhHttpServer &) = delete;

  void get(const std::string &pattern, Handler handler);
  void post(const std::string &pattern, Handler handler);
  void put(const std::string &pattern, Handler handler);
  void del(const std::string &pattern, Handler handler);
  void sse(const std::string &pattern, SseHandler handler);
  // A GET answered as it goes (chunked), for as long as the handler keeps
  // writing: a Motion JPEG, a log's tail. The handler runs on a connection's
  // thread and must return once its writer says false -- stop() waits for it
  // -- so one that waits for something to send asks the writer (zero bytes)
  // now and then.
  void stream(const std::string &pattern, const std::string &contentType,
              StreamHandler handler);

  // Serve over HTTPS. Must be called before start().
  bool enableTls(const std::string &certPath, const std::string &keyPath);

  // Bind and start the listen loop on a background thread. Returns once bound.
  bool start(const PhEndpoint &endpoint);
  void stop();
  bool isRunning() const;
  uint16_t port() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
