#include "network/PhHttpServer.hpp"

#include "core/PhString.hpp"
#include "network/PhHttpSseSink.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <thread>
#include <vector>

#include <httplib.h>

std::string PhHttpServer::Request::header(const std::string &key) const {
  // Header names are case-insensitive, and clients do lowercase them (Node's
  // HTTP stack sends `authorization`).
  for (const auto &[name, value] : headers)
    if (PhString::equalsIgnoreCase(name, key))
      return value;
  return {};
}

std::string PhHttpServer::Request::param(const std::string &key) const {
  auto it = params.find(key);
  return it == params.end() ? std::string() : it->second;
}

void PhHttpServer::Reply::set(int s, std::string b, std::string ct) {
  status = s;
  body = std::move(b);
  contentType = std::move(ct);
}

namespace {

struct Route {
  enum class Kind { Plain, Stream, Sse, Socket };

  PhHttpServer::RouteId id = 0;
  Kind kind = Kind::Plain;
  std::string path;
  // A path holding a regular expression's sign is one, for the whole path.
  // Not a dot alone: "/index.m3u8" is a file's name.
  std::optional<std::regex> pattern;
  std::vector<std::string> methods;
  PhHttpServer::Handler handler;
  PhHttpServer::StreamHandler streamHandler;
  PhHttpServer::SseHandler sseHandler;
  PhHttpServer::Gate gate;
  PhHttpServer::SocketHandler socketHandler;
  std::string contentType;
  size_t maxBodySize = PhHttpServer::kDefaultMaxBodySize;

  // Ends its streams; removeRoute() then waits for `running` to reach 0.
  std::atomic<bool> removed{false};
  std::mutex mutex;
  std::condition_variable idle;
  int running = 0;

  bool serves(const std::string &asked) const {
    return pattern ? std::regex_match(asked, *pattern) : asked == path;
  }

  bool takes(const std::string &method) const {
    const std::string &asked = method == "HEAD" ? "GET" : method;
    return std::ranges::find(methods, asked) != methods.end();
  }
};

// The library's route for every WebSocket. Not written as the one for every
// other path, to tell which of the two a request came by.
constexpr const char *kAnySocket = "(.*)";
// Nobody has more to say at once.
constexpr size_t kMostInMessage = 1u << 20;

class SocketOf final : public PhHttpServer::Socket {
public:
  SocketOf(httplib::ws::WebSocket &socket, std::shared_ptr<Route> route,
           std::shared_ptr<std::atomic<bool>> stopping)
      : _socket(socket), _route(std::move(route)),
        _stopping(std::move(stopping)) {}

  Received receive(std::string &message,
                   std::chrono::milliseconds timeout) override {
    if (*_stopping || _route->removed)
      return Received::Closed;
    // ⚠️0 is the library's "for good".
    _socket.set_read_timeout(std::max(timeout, std::chrono::milliseconds(1)));
    switch (_socket.read(message)) {
    case httplib::ws::Text:
      return Received::Text;
    case httplib::ws::Binary:
      return Received::Binary;
    case httplib::ws::Timeout:
      return Received::Nothing;
    default:
      return Received::Closed;
    }
  }
  bool sendText(const std::string &text) override { return _socket.send(text); }
  bool sendBinary(std::string_view data) override {
    return _socket.send(data.data(), data.size());
  }

private:
  httplib::ws::WebSocket &_socket;
  std::shared_ptr<Route> _route;
  std::shared_ptr<std::atomic<bool>> _stopping;
};

// Held for as long as one of a route's handlers runs. A streamed response's
// is held by its content provider, which lives until the response is sent.
class Running {
public:
  explicit Running(std::shared_ptr<Route> route) : _route(std::move(route)) {
    std::lock_guard lock(_route->mutex);
    ++_route->running;
  }
  ~Running() {
    {
      std::lock_guard lock(_route->mutex);
      --_route->running;
    }
    _route->idle.notify_all();
  }
  Running(const Running &) = delete;
  Running &operator=(const Running &) = delete;

private:
  std::shared_ptr<Route> _route;
};

PhHttpServer::Request toRequest(const httplib::Request &req) {
  PhHttpServer::Request r;
  r.method = req.method;
  r.path = req.path;
  r.body = req.body;
  r.remoteAddress = req.remote_addr;
  for (const auto &[k, v] : req.headers)
    r.headers[k] = v;
  for (const auto &[k, v] : req.params)
    r.params[k] = v;
  return r;
}

void reply(httplib::Response &res, const PhHttpServer::Reply &reply) {
  res.status = reply.status;
  for (const auto &[key, value] : reply.headers)
    res.set_header(key, value);
  res.set_content(reply.body, reply.contentType);
}

} // namespace

struct PhHttpServer::Impl {
  std::unique_ptr<httplib::Server> server;
  std::jthread thread;

  mutable std::mutex mutex;
  std::vector<std::shared_ptr<Route>> routes;
  RouteId nextId = 1;

  // Read by streamed responses' writers, so they end before stop() waits for
  // them.
  std::shared_ptr<std::atomic<bool>> stopping =
      std::make_shared<std::atomic<bool>>(false);
  std::string certPath;
  std::string keyPath;
  bool tls = false;
  uint16_t boundPort = 0;
  bool running = false;

  RouteId add(std::shared_ptr<Route> route) {
    if (route->path.find_first_of("^$|()[]{}*+?\\") != std::string::npos) {
      try {
        route->pattern.emplace(route->path);
      } catch (const std::regex_error &) {
        return 0;
      }
    }
    std::lock_guard lock(mutex);
    for (const auto &other : routes)
      if (other->path == route->path)
        for (const auto &method : route->methods)
          if (other->takes(method))
            return 0;
    route->id = nextId++;
    routes.push_back(route);
    return route->id;
  }

  // The route that serves `method` on the path, or the answer why none does.
  // A path written out wins over a pattern that also matches it.
  std::shared_ptr<Route> find(const httplib::Request &req,
                              httplib::Response &res) const {
    std::string allowed;
    {
      std::lock_guard lock(mutex);
      for (const bool patterns : {false, true})
        for (const auto &route : routes) {
          if (route->kind == Route::Kind::Socket ||
              route->pattern.has_value() != patterns ||
              !route->serves(req.path))
            continue;
          if (route->takes(req.method))
            return route;
          for (const auto &method : route->methods)
            allowed += (allowed.empty() ? "" : ", ") + method;
        }
    }
    if (allowed.empty()) {
      res.status = 404;
      res.set_content("Not Found", "text/plain");
    } else {
      res.status = 405;
      res.set_header("Allow", allowed);
      res.set_content("Method Not Allowed", "text/plain");
    }
    return nullptr;
  }

  std::shared_ptr<Route> findSocket(const std::string &path) const {
    std::lock_guard lock(mutex);
    for (const bool patterns : {false, true})
      for (const auto &route : routes)
        if (route->kind == Route::Kind::Socket &&
            route->pattern.has_value() == patterns && route->serves(path))
          return route;
    return nullptr;
  }

  // Whether a request for a WebSocket was answered instead.
  bool refuse(const httplib::Request &req, httplib::Response &res) const {
    const auto route = findSocket(req.path);
    Reply answer;
    if (!route)
      answer.set(404, "Not Found");
    else if (const Running running(route);
             route->removed || route->gate(toRequest(req), answer))
      return false;
    reply(res, answer);
    return true;
  }

  void serveSocket(const httplib::Request &req,
                   httplib::ws::WebSocket &socket) const {
    const auto route = findSocket(req.path);
    if (!route)
      return;
    const Running running(route);
    // ⚠️Not closed with a Close frame at the end: the library then waits some
    // seconds for the client's, and whoever removes the route for that.
    SocketOf wrapped(socket, route, stopping);
    if (!route->removed)
      route->socketHandler(toRequest(req), wrapped);
  }

  void serve(const httplib::Request &req, httplib::Response &res,
             const httplib::ContentReader *reader) {
    auto route = find(req, res);
    if (!route)
      return;
    auto running = std::make_shared<Running>(route);
    if (route->removed) {
      res.status = 404;
      return;
    }
    if (route->kind == Route::Kind::Stream) {
      serveStream(req, res, route, running);
      return;
    }
    if (route->kind == Route::Kind::Sse) {
      res.set_chunked_content_provider(
          "text/event-stream",
          [route, running](size_t /*offset*/, httplib::DataSink &sink) {
            PhHttpSseSink wrapper(&sink);
            route->sseHandler(wrapper);
            sink.done();
            return true;
          });
      return;
    }

    PhHttpServer::Request request = toRequest(req);
    if (reader) {
      // Refused before reading when the client says how long it is.
      const std::string length = req.get_header_value("Content-Length");
      size_t declared = 0;
      if (!length.empty() &&
          std::from_chars(length.data(), length.data() + length.size(),
                          declared)
                  .ec == std::errc() &&
          declared > route->maxBodySize) {
        res.status = 413;
        res.set_content("Payload Too Large", "text/plain");
        return;
      }
      bool tooLarge = false;
      size_t taken = 0;
      const auto fits = [&](size_t size) {
        taken += size;
        tooLarge = tooLarge || taken > route->maxBodySize;
        return !tooLarge;
      };
      if (req.is_multipart_form_data()) {
        // ⚠️Read part by part: the plain reader hands over a multipart body
        // as it is, its boundaries included.
        (*reader)(
            [&](const httplib::FormData &part) {
              request.form.push_back({part.name,
                                      part.filename,
                                      part.content_type.empty()
                                          ? std::string("text/plain")
                                          : part.content_type,
                                      {}});
              return true;
            },
            [&](const char *data, size_t size) {
              if (!fits(size) || request.form.empty())
                return false;
              request.form.back().content.append(data, size);
              return true;
            });
      } else {
        (*reader)([&](const char *data, size_t size) {
          if (!fits(size))
            return false;
          request.body.append(data, size);
          return true;
        });
      }
      if (tooLarge) {
        res.status = 413;
        res.set_content("Payload Too Large", "text/plain");
        return;
      }
    }
    PhHttpServer::Reply answer;
    route->handler(request, answer);
    reply(res, answer);
  }

  void serveStream(const httplib::Request &req, httplib::Response &res,
                   const std::shared_ptr<Route> &route,
                   const std::shared_ptr<Running> &running) {
    res.set_chunked_content_provider(
        route->contentType,
        [route, running, request = toRequest(req),
         stopping = stopping](size_t /*offset*/, httplib::DataSink &sink) {
          PhHttpServer::StreamWriter write = [&](const char *data,
                                                 size_t size) {
            if (*stopping || route->removed ||
                (sink.is_writable && !sink.is_writable()))
              return false;
            return size == 0 || sink.write(data, size);
          };
          route->streamHandler(request, write);
          sink.done();
          return true;
        });
  }
};

PhHttpServer::PhHttpServer() : _impl(std::make_unique<Impl>()) {}
PhHttpServer::~PhHttpServer() { stop(); }

PhHttpServer::RouteId PhHttpServer::addRoute(const std::string &path,
                                             std::vector<std::string> methods,
                                             Handler handler,
                                             size_t maxBodySize) {
  auto route = std::make_shared<Route>();
  route->path = path;
  route->methods = std::move(methods);
  route->handler = std::move(handler);
  route->maxBodySize = maxBodySize;
  return _impl->add(std::move(route));
}

PhHttpServer::RouteId PhHttpServer::addStream(const std::string &path,
                                              const std::string &contentType,
                                              StreamHandler handler) {
  auto route = std::make_shared<Route>();
  route->kind = Route::Kind::Stream;
  route->path = path;
  route->methods = {"GET"};
  route->contentType = contentType;
  route->streamHandler = std::move(handler);
  return _impl->add(std::move(route));
}

PhHttpServer::RouteId PhHttpServer::addSse(const std::string &path,
                                           SseHandler handler) {
  auto route = std::make_shared<Route>();
  route->kind = Route::Kind::Sse;
  route->path = path;
  route->methods = {"GET"};
  route->sseHandler = std::move(handler);
  return _impl->add(std::move(route));
}

PhHttpServer::RouteId PhHttpServer::addSocket(const std::string &path,
                                              Gate gate,
                                              SocketHandler handler) {
  auto route = std::make_shared<Route>();
  route->kind = Route::Kind::Socket;
  route->path = path;
  // No method of HTTP: it is next to a GET on the path.
  route->methods = {"WebSocket"};
  route->gate = std::move(gate);
  route->socketHandler = std::move(handler);
  return _impl->add(std::move(route));
}

void PhHttpServer::removeRoute(RouteId id) {
  std::shared_ptr<Route> route;
  {
    std::lock_guard lock(_impl->mutex);
    const auto found = std::ranges::find(_impl->routes, id, &Route::id);
    if (found == _impl->routes.end())
      return;
    route = *found;
    _impl->routes.erase(found);
  }
  route->removed = true;
  std::unique_lock lock(route->mutex);
  route->idle.wait(lock, [&] { return route->running == 0; });
}

bool PhHttpServer::hasRoutes() const {
  std::lock_guard lock(_impl->mutex);
  return !_impl->routes.empty();
}

PhHttpServer::RouteId PhHttpServer::get(const std::string &path,
                                        Handler handler) {
  return addRoute(path, {"GET"}, std::move(handler));
}
PhHttpServer::RouteId PhHttpServer::post(const std::string &path,
                                         Handler handler) {
  return addRoute(path, {"POST"}, std::move(handler));
}
PhHttpServer::RouteId PhHttpServer::put(const std::string &path,
                                        Handler handler) {
  return addRoute(path, {"PUT"}, std::move(handler));
}
PhHttpServer::RouteId PhHttpServer::del(const std::string &path,
                                        Handler handler) {
  return addRoute(path, {"DELETE"}, std::move(handler));
}
PhHttpServer::RouteId PhHttpServer::sse(const std::string &path,
                                        SseHandler handler) {
  return addSse(path, std::move(handler));
}
PhHttpServer::RouteId PhHttpServer::stream(const std::string &path,
                                           const std::string &contentType,
                                           StreamHandler handler) {
  return addStream(path, contentType, std::move(handler));
}

bool PhHttpServer::enableTls(const std::string &certPath,
                             const std::string &keyPath) {
  _impl->certPath = certPath;
  _impl->keyPath = keyPath;
  _impl->tls = true;
  return true;
}

bool PhHttpServer::start(const PhEndpoint &endpoint) {
  if (_impl->running) {
    return false;
  }
  if (_impl->tls) {
    _impl->server = std::make_unique<httplib::SSLServer>(
        _impl->certPath.c_str(), _impl->keyPath.c_str());
  } else {
    _impl->server = std::make_unique<httplib::Server>();
  }
  if (!_impl->server->is_valid()) {
    _impl->server.reset();
    return false;
  }

  // One route of the library's for every path: its routes can only be added
  // before it listens, and ours come and go while it does.
  Impl *impl = _impl.get();
  const std::string anyPath = ".*";
  _impl->server->Get(
      anyPath, [impl](const httplib::Request &req, httplib::Response &res) {
        impl->serve(req, res, nullptr);
      });
  const auto withBody = [impl](const httplib::Request &req,
                               httplib::Response &res,
                               const httplib::ContentReader &reader) {
    impl->serve(req, res, &reader);
  };
  _impl->server->Post(anyPath, withBody);
  _impl->server->Put(anyPath, withBody);
  _impl->server->Patch(anyPath, withBody);
  _impl->server->Delete(anyPath, withBody);
  _impl->server->set_websocket_max_message_length(kMostInMessage);
  _impl->server->WebSocket(kAnySocket, [impl](const httplib::Request &req,
                                              httplib::ws::WebSocket &socket) {
    impl->serveSocket(req, socket);
  });
  _impl->server->set_pre_request_handler(
      [impl](const httplib::Request &req, httplib::Response &res) {
        return req.matched_route == kAnySocket && impl->refuse(req, res)
                   ? httplib::Server::HandlerResponse::Handled
                   : httplib::Server::HandlerResponse::Unhandled;
      });
  *_impl->stopping = false;

  // ⚠️ Not the library's default, SO_REUSEPORT: a second server on the port
  // would bind happily, and the kernel would hand each connection to either.
  // Two editors open answered half of every MCP client's calls from the wrong
  // one ("object not found") with nothing to say why. A port in use is refused.
  _impl->server->set_socket_options([](socket_t sock) {
#ifdef _WIN32
    httplib::set_socket_opt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
    // Restarting straight after a stop still finds its port free.
    httplib::set_socket_opt(sock, SOL_SOCKET, SO_REUSEADDR, 1);
#endif
  });

  const std::string host = endpoint.address().toString();
  int actualPort = 0;
  if (endpoint.port() == 0) {
    actualPort = _impl->server->bind_to_any_port(host);
    if (actualPort < 0) {
      _impl->server.reset();
      return false;
    }
  } else {
    if (!_impl->server->bind_to_port(host, endpoint.port())) {
      _impl->server.reset();
      return false;
    }
    actualPort = endpoint.port();
  }
  _impl->boundPort = static_cast<uint16_t>(actualPort);
  _impl->running = true;

  httplib::Server *server = _impl->server.get();
  _impl->thread = std::jthread([server] { server->listen_after_bind(); });
  return true;
}

void PhHttpServer::stop() {
  // Streamed responses first: the server waits for their handlers.
  *_impl->stopping = true;
  if (_impl->server) {
    _impl->server->stop();
  }
  if (_impl->thread.joinable()) {
    _impl->thread.join();
  }
  _impl->server.reset();
  _impl->running = false;
  _impl->boundPort = 0;
}

bool PhHttpServer::isRunning() const { return _impl->running; }
uint16_t PhHttpServer::port() const { return _impl->boundPort; }
