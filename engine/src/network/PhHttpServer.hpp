#pragma once

#include "network/PhEndpoint.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

class PhHttpSseSink;

// A threaded HTTP/HTTPS server. Routes come and go from any thread, before or
// while it runs; the listen loop runs on a background thread. Backed by
// cpp-httplib.
//
// A route's path is the path, or -- when it holds one of ^$|()[]{}*+?\ -- a
// regular expression the whole path matches ("/hls/.+"; a dot alone is a
// file's name). A path written out wins over a pattern that also matches it.
class PH_API PhHttpServer {
public:
  // A part of a multipart/form-data body.
  struct FormPart {
    std::string name;
    // Set for a file.
    std::string filename;
    std::string contentType;
    std::string content;
  };

  struct Request {
    std::string method;
    std::string path;
    std::string body;
    std::unordered_map<std::string, std::string> headers;
    std::unordered_map<std::string, std::string> params; // query parameters
    // A multipart/form-data body, part by part, in the order sent: the
    // body is then empty.
    std::vector<FormPart> form;
    // The peer of the connection (a proxy's, behind one).
    std::string remoteAddress;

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
  // gone, the route was removed or the server is stopping. Zero bytes only
  // asks whether to go on.
  using StreamWriter = std::function<bool(const char *, size_t)>;
  using StreamHandler = std::function<void(const Request &, StreamWriter &)>;

  // A client's end of a WebSocket, for as long as the handler runs, on its
  // thread.
  class PH_API Socket {
  public:
    enum class Received { Nothing, Text, Binary, Closed };

    virtual ~Socket() = default;
    // The next message, or Nothing when none is whole within `timeout`. Closed
    // once the client has gone, the route was removed or the server is
    // stopping.
    virtual Received receive(std::string &message,
                             std::chrono::milliseconds timeout) = 0;
    // False once it cannot be sent to.
    virtual bool sendText(const std::string &text) = 0;
    virtual bool sendBinary(std::string_view data) = 0;
  };
  // Whether to go on with the request; its reply is the answer when not.
  using Gate = std::function<bool(const Request &, Reply &)>;
  using SocketHandler = std::function<void(const Request &, Socket &)>;

  // 0 is no route.
  using RouteId = uint64_t;
  // What a route takes when it does not say: the library's own limit.
  static constexpr size_t kDefaultMaxBodySize = 100u << 20;

  PhHttpServer();
  ~PhHttpServer();

  PhHttpServer(const PhHttpServer &) = delete;
  PhHttpServer &operator=(const PhHttpServer &) = delete;

  // `methods` among GET, POST, PUT, PATCH, DELETE. A body over `maxBodySize`
  // is answered 413 before the handler. 0 when one of the methods on the path
  // is taken, or the pattern is not a regular expression.
  RouteId addRoute(const std::string &path, std::vector<std::string> methods,
                   Handler handler, size_t maxBodySize = kDefaultMaxBodySize);
  // A GET answered as it goes (chunked), for as long as the handler keeps
  // writing: a Motion JPEG, a log's tail. The handler runs on a connection's
  // thread and must return once its writer says false -- removeRoute() and
  // stop() wait for it -- so one that waits for something to send asks the
  // writer (zero bytes) now and then.
  RouteId addStream(const std::string &path, const std::string &contentType,
                    StreamHandler handler);
  RouteId addSse(const std::string &path, SseHandler handler);
  // WebSockets on the path, next to what else it serves. `gate` is asked before
  // the connection becomes one. The handler has a connection's thread until it
  // returns, which closes the socket: it receives with a short timeout, and
  // sends in between.
  RouteId addSocket(const std::string &path, Gate gate, SocketHandler handler);
  // Returns once none of the route's handlers runs, so what they use can go
  // next. ⚠️Never from one of its own handlers: it would wait for itself.
  void removeRoute(RouteId route);
  bool hasRoutes() const;

  RouteId get(const std::string &path, Handler handler);
  RouteId post(const std::string &path, Handler handler);
  RouteId put(const std::string &path, Handler handler);
  RouteId del(const std::string &path, Handler handler);
  RouteId sse(const std::string &path, SseHandler handler);
  RouteId stream(const std::string &path, const std::string &contentType,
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
