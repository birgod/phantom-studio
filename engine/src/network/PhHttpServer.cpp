#include "network/PhHttpServer.hpp"

#include "network/PhHttpSseSink.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <memory>
#include <thread>
#include <vector>

#include <httplib.h>

std::string PhHttpServer::Request::header(const std::string &key) const {
  // Header names are case-insensitive, and clients do lowercase them (Node's
  // HTTP stack sends `authorization`).
  const auto sameName = [&](const std::string &name) {
    return std::ranges::equal(name, key, [](unsigned char a, unsigned char b) {
      return std::tolower(a) == std::tolower(b);
    });
  };
  for (const auto &[name, value] : headers)
    if (sameName(name))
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
  std::string method;
  std::string pattern;
  PhHttpServer::Handler handler;
};

struct SseRoute {
  std::string pattern;
  PhHttpServer::SseHandler handler;
};

struct StreamRoute {
  std::string pattern;
  std::string contentType;
  PhHttpServer::StreamHandler handler;
};

PhHttpServer::Request toRequest(const httplib::Request &req) {
  PhHttpServer::Request r;
  r.method = req.method;
  r.path = req.path;
  r.body = req.body;
  for (const auto &[k, v] : req.headers) {
    r.headers[k] = v;
  }
  for (const auto &[k, v] : req.params) {
    r.params[k] = v;
  }
  return r;
}

void installRoute(httplib::Server &server, const Route &route) {
  auto fn = [handler = route.handler](const httplib::Request &req,
                                      httplib::Response &res) {
    PhHttpServer::Reply reply;
    handler(toRequest(req), reply);
    res.status = reply.status;
    for (const auto &[key, value] : reply.headers)
      res.set_header(key, value);
    res.set_content(reply.body, reply.contentType);
  };
  if (route.method == "GET") {
    server.Get(route.pattern, fn);
  } else if (route.method == "POST") {
    server.Post(route.pattern, fn);
  } else if (route.method == "PUT") {
    server.Put(route.pattern, fn);
  } else if (route.method == "DELETE") {
    server.Delete(route.pattern, fn);
  }
}

void installSse(httplib::Server &server, const SseRoute &route) {
  server.Get(route.pattern, [handler = route.handler](const httplib::Request &,
                                                      httplib::Response &res) {
    res.set_chunked_content_provider(
        "text/event-stream",
        [handler](size_t /*offset*/, httplib::DataSink &sink) {
          PhHttpSseSink wrapper(&sink);
          handler(wrapper);
          sink.done();
          return true;
        });
  });
}

void installStream(httplib::Server &server, const StreamRoute &route,
                   const std::shared_ptr<std::atomic<bool>> &stopping) {
  server.Get(route.pattern, [route, stopping](const httplib::Request &req,
                                              httplib::Response &res) {
    res.set_chunked_content_provider(
        route.contentType,
        [handler = route.handler, request = toRequest(req),
         stopping](size_t /*offset*/, httplib::DataSink &sink) {
          PhHttpServer::StreamWriter write = [&](const char *data,
                                                 size_t size) {
            if (*stopping || (sink.is_writable && !sink.is_writable()))
              return false;
            return size == 0 || sink.write(data, size);
          };
          handler(request, write);
          sink.done();
          return true;
        });
  });
}

} // namespace

struct PhHttpServer::Impl {
  std::unique_ptr<httplib::Server> server;
  std::jthread thread;
  std::vector<Route> routes;
  std::vector<SseRoute> sseRoutes;
  std::vector<StreamRoute> streamRoutes;
  // Read by streamed responses' writers, so they end before stop() waits for
  // them.
  std::shared_ptr<std::atomic<bool>> stopping =
      std::make_shared<std::atomic<bool>>(false);
  std::string certPath;
  std::string keyPath;
  bool tls = false;
  uint16_t boundPort = 0;
  bool running = false;
};

PhHttpServer::PhHttpServer() : _impl(std::make_unique<Impl>()) {}
PhHttpServer::~PhHttpServer() { stop(); }

void PhHttpServer::get(const std::string &pattern, Handler handler) {
  _impl->routes.push_back({"GET", pattern, std::move(handler)});
}
void PhHttpServer::post(const std::string &pattern, Handler handler) {
  _impl->routes.push_back({"POST", pattern, std::move(handler)});
}
void PhHttpServer::put(const std::string &pattern, Handler handler) {
  _impl->routes.push_back({"PUT", pattern, std::move(handler)});
}
void PhHttpServer::del(const std::string &pattern, Handler handler) {
  _impl->routes.push_back({"DELETE", pattern, std::move(handler)});
}
void PhHttpServer::sse(const std::string &pattern, SseHandler handler) {
  _impl->sseRoutes.push_back({pattern, std::move(handler)});
}
void PhHttpServer::stream(const std::string &pattern,
                          const std::string &contentType,
                          StreamHandler handler) {
  _impl->streamRoutes.push_back({pattern, contentType, std::move(handler)});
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

  for (const auto &route : _impl->routes) {
    installRoute(*_impl->server, route);
  }
  for (const auto &route : _impl->sseRoutes) {
    installSse(*_impl->server, route);
  }
  *_impl->stopping = false;
  for (const auto &route : _impl->streamRoutes) {
    installStream(*_impl->server, route, _impl->stopping);
  }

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
