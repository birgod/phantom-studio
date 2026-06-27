#include "PhMcpServer.hpp"
#include "PhJsonRpcPeer.hpp"
#include "PhStdioTransport.hpp"
#include "PhToolCatalog.hpp"
#include <exception>

namespace {
constexpr const char *kDefaultProtocolVersion = "2025-06-18";
} // namespace

struct PhMcpServer::Impl {
  PhToolCatalog catalog;
  std::string serverName = "PhantomStudio";
  std::string serverVersion = "0.1.0";
  std::unique_ptr<PhJsonRpcPeer> peer;
  bool initialized = false;

  void installProtocol(PhJsonRpcPeer &p) {
    using Json = PhJsonRpcPeer::Json;
    using Error = PhJsonRpcPeer::Error;

    p.setMethod("initialize", [this](const Json &params) -> Json {
      const std::string version =
          params.value("protocolVersion", kDefaultProtocolVersion);
      return Json{
          {"protocolVersion", version},
          {"capabilities", {{"tools", Json::object()}}},
          {"serverInfo", {{"name", serverName}, {"version", serverVersion}}}};
    });

    // Client handshake completion; nothing to do.
    p.setNotification("notifications/initialized", [](const Json &) {});

    p.setMethod("ping", [](const Json &) -> Json { return Json::object(); });

    p.setMethod("tools/list", [this](const Json &) -> Json {
      return Json{{"tools", catalog.listJson()}};
    });

    p.setMethod("tools/call", [this](const Json &params) -> Json {
      const std::string name = params.value("name", std::string());
      if (!catalog.has(name)) {
        throw Error{
            PhJsonRpcPeer::kMethodNotFound, "unknown tool: " + name, {}};
      }
      const Json args =
          params.contains("arguments") ? params["arguments"] : Json::object();
      // Tool execution failures are reported in-band (isError), not as protocol
      // errors, per MCP.
      try {
        Json result = catalog.call(name, args);
        return Json{{"content", {{{"type", "text"}, {"text", result.dump()}}}},
                    {"isError", false}};
      } catch (const std::exception &e) {
        return Json{{"content", {{{"type", "text"}, {"text", e.what()}}}},
                    {"isError", true}};
      }
    });
  }
};

PhMcpServer::PhMcpServer() : _impl(std::make_unique<Impl>()) {}

PhMcpServer::~PhMcpServer() { stop(); }

bool PhMcpServer::initialize() {
  if (_impl->initialized)
    return false;
  _impl->catalog.installReflectionTools();
  _impl->initialized = true;
  return true;
}

void PhMcpServer::finalize() {
  if (!_impl->initialized)
    return;
  stop();
  _impl->initialized = false;
}

PhToolCatalog &PhMcpServer::catalog() { return _impl->catalog; }

void PhMcpServer::setServerInfo(const std::string &name,
                                const std::string &version) {
  _impl->serverName = name;
  _impl->serverVersion = version;
}

void PhMcpServer::serve(std::unique_ptr<PhRpcTransport> transport) {
  stop();
  _impl->peer = std::make_unique<PhJsonRpcPeer>(std::move(transport));
  _impl->installProtocol(*_impl->peer);
  _impl->peer->start();
}

void PhMcpServer::serveStdio() { serve(std::make_unique<PhStdioTransport>()); }

void PhMcpServer::stop() {
  if (_impl->peer) {
    _impl->peer->stop();
    _impl->peer.reset();
  }
}

bool PhMcpServer::isServing() const { return _impl->peer != nullptr; }
