#include "network/PhHttpRouter.hpp"

#include <format>
#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>

struct PhHttpRouter::Impl {
  struct Server {
    std::string address;
    uint16_t port = 0;
    Tls tls;
    PhHttpServer http;
    size_t routes = 0;
  };
  struct Entry {
    std::shared_ptr<Server> server;
    PhHttpServer::RouteId id = 0;
  };

  mutable std::mutex mutex;
  std::map<std::pair<std::string, uint16_t>, std::shared_ptr<Server>> servers;
  std::unordered_map<Route, Entry> routes;
  Route nextRoute = 1;

  template <typename AddTo>
  Route add(const PhEndpoint &endpoint, const std::string &path, const Tls &tls,
            std::string &why, AddTo addTo) {
    std::lock_guard lock(mutex);
    const std::string address = endpoint.address().toString();
    std::shared_ptr<Server> server;
    if (endpoint.port() != 0)
      if (const auto found = servers.find({address, endpoint.port()});
          found != servers.end())
        server = found->second;
    if (server && !(server->tls == tls)) {
      why = std::format("Port {} is served already with {}.", server->port,
                        server->tls.certPath.empty() ? "HTTP, not HTTPS"
                                                     : "another certificate");
      return 0;
    }
    const bool fresh = !server;
    if (fresh) {
      server = std::make_shared<Server>();
      server->address = address;
      server->tls = tls;
      if (!tls.certPath.empty())
        server->http.enableTls(tls.certPath, tls.keyPath);
      if (!server->http.start(endpoint)) {
        why = tls.certPath.empty()
                  ? std::format("Port {} cannot be served (another program "
                                "has it?).",
                                endpoint.port())
                  : std::format("Port {} cannot be served (another program "
                                "has it, or the certificate or key cannot be "
                                "read?).",
                                endpoint.port());
        return 0;
      }
      server->port = server->http.port();
    }
    const PhHttpServer::RouteId id = addTo(server->http);
    if (id == 0) {
      why = std::format("{} on port {} is served already.", path, server->port);
      if (fresh)
        server->http.stop();
      return 0;
    }
    if (fresh)
      servers[{address, server->port}] = server;
    ++server->routes;
    const Route route = nextRoute++;
    routes[route] = {server, id};
    return route;
  }
};

PhHttpRouter &PhHttpRouter::shared() {
  static PhHttpRouter router;
  return router;
}

PhHttpRouter::PhHttpRouter() : _impl(std::make_unique<Impl>()) {}
PhHttpRouter::~PhHttpRouter() = default;

PhHttpRouter::Route PhHttpRouter::add(const PhEndpoint &endpoint,
                                      const std::string &path,
                                      std::vector<std::string> methods,
                                      PhHttpServer::Handler handler,
                                      std::string &why, size_t maxBodySize,
                                      const Tls &tls) {
  return _impl->add(endpoint, path, tls, why, [&](PhHttpServer &http) {
    return http.addRoute(path, std::move(methods), std::move(handler),
                         maxBodySize);
  });
}

PhHttpRouter::Route PhHttpRouter::addStream(const PhEndpoint &endpoint,
                                            const std::string &path,
                                            const std::string &contentType,
                                            PhHttpServer::StreamHandler handler,
                                            std::string &why, const Tls &tls) {
  return _impl->add(endpoint, path, tls, why, [&](PhHttpServer &http) {
    return http.addStream(path, contentType, std::move(handler));
  });
}

PhHttpRouter::Route PhHttpRouter::addSocket(const PhEndpoint &endpoint,
                                            const std::string &path,
                                            PhHttpServer::Gate gate,
                                            PhHttpServer::SocketHandler handler,
                                            std::string &why, const Tls &tls) {
  return _impl->add(endpoint, path, tls, why, [&](PhHttpServer &http) {
    return http.addSocket(path, std::move(gate), std::move(handler));
  });
}

void PhHttpRouter::remove(Route route) {
  Impl::Entry entry;
  bool last = false;
  {
    std::lock_guard lock(_impl->mutex);
    const auto found = _impl->routes.find(route);
    if (found == _impl->routes.end())
      return;
    entry = std::move(found->second);
    _impl->routes.erase(found);
    // Out of the table before it stops, so a route added meanwhile starts a
    // server of its own rather than joining one about to go.
    last = --entry.server->routes == 0;
    if (last)
      _impl->servers.erase({entry.server->address, entry.server->port});
  }
  // Outside the lock: a handler may take its time (a webhook waiting for its
  // reply), and the other routes need not wait for it.
  entry.server->http.removeRoute(entry.id);
  if (last)
    entry.server->http.stop();
}

uint16_t PhHttpRouter::port(Route route) const {
  std::lock_guard lock(_impl->mutex);
  const auto found = _impl->routes.find(route);
  return found == _impl->routes.end() ? 0 : found->second.server->port;
}
