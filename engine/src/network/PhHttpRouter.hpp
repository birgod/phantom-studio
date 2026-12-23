#pragma once

#include "network/PhEndpoint.hpp"
#include "network/PhHttpServer.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Routes of different owners on one port: a PhHttpServer per endpoint, started
// by its first route and stopped when its last goes. Process-wide, as a port
// is -- two of these would bind the same port twice and one would fail.
//
// ⚠️A route's handler must not add or remove routes: removing waits for the
// handlers of the route to return.
class PH_API PhHttpRouter {
public:
  struct Tls {
    std::string certPath;
    std::string keyPath;
    bool operator==(const Tls &) const = default;
  };
  // 0 is no route.
  using Route = uint64_t;

  static PhHttpRouter &shared();

  PhHttpRouter();
  ~PhHttpRouter();
  PhHttpRouter(const PhHttpRouter &) = delete;
  PhHttpRouter &operator=(const PhHttpRouter &) = delete;

  // 0, and why, when the port cannot be had, is served with another TLS, or
  // one of the methods on the path is taken. Port 0 is a free port, never
  // another route's.
  Route add(const PhEndpoint &endpoint, const std::string &path,
            std::vector<std::string> methods, PhHttpServer::Handler handler,
            std::string &why,
            size_t maxBodySize = PhHttpServer::kDefaultMaxBodySize,
            const Tls &tls = {});
  Route addStream(const PhEndpoint &endpoint, const std::string &path,
                  const std::string &contentType,
                  PhHttpServer::StreamHandler handler, std::string &why,
                  const Tls &tls = {});
  Route addSocket(const PhEndpoint &endpoint, const std::string &path,
                  PhHttpServer::Gate gate, PhHttpServer::SocketHandler handler,
                  std::string &why, const Tls &tls = {});
  // Returns once none of the route's handlers runs.
  void remove(Route route);
  // The port a route is served on: the one bound, for an endpoint of port 0.
  uint16_t port(Route route) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
