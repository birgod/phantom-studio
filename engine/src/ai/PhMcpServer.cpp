#include "PhMcpServer.hpp"
#include "PhHttpServer.hpp"
#include "PhIpAddress.hpp"
#include "PhJsonRpcPeer.hpp"
#include "PhReflection.hpp"
#include "PhStdioTransport.hpp"
#include "PhToolCatalog.hpp"
#include <algorithm>
#include <exception>
#include <mutex>
#include <unordered_map>

namespace {
constexpr const char *kDefaultProtocolVersion = "2025-06-18";

// The agent named by the HTTP request being handled. JSON-RPC dispatch is
// synchronous on the request thread, so this is how a tool learns who asked.
thread_local std::string currentAgent;
} // namespace

struct PhMcpServer::Impl {
  PhToolCatalog catalog;
  std::string serverName = "PhantomStudio";
  std::string serverVersion = "0.1.0";

  // Streaming transport session (stdio / in-memory): owns a reader loop.
  std::unique_ptr<PhJsonRpcPeer> streamPeer;
  // HTTP session: a dispatch-only peer driven per POST, behind an HTTP server.
  std::unique_ptr<PhJsonRpcPeer> httpPeer;
  std::unique_ptr<PhHttpServer> httpServer;

  // How a tool's handler is executed. The default runs it inline on the
  // dispatching thread; an editor marshals it onto its GUI/runtime thread so
  // live-scene mutations stay on the owning thread. Must run synchronously.
  std::function<void(std::function<void()>)> dispatcher =
      [](const std::function<void()> &task) { task(); };

  std::string authToken;                  // empty = no HTTP auth
  std::vector<std::string> toolAllowlist; // empty = all tools allowed

  bool initialized = false;

  std::mutex approvalMutex;
  std::unordered_map<std::string, ApprovalHandler> approvalHandlers;
  std::unordered_map<std::string, ToolCallHandler> toolCallHandlers;

  ApprovalHandler approvalHandlerForRequest() {
    if (currentAgent.empty())
      return {};
    std::lock_guard lock(approvalMutex);
    auto it = approvalHandlers.find(currentAgent);
    return it == approvalHandlers.end() ? ApprovalHandler{} : it->second;
  }

  static PhJsonRpcPeer::Json approvalToolSpec() {
    using Json = PhJsonRpcPeer::Json;
    return Json{
        {"name", kApprovalToolName},
        {"description", "Ask the Phantom Studio user whether a tool may run."},
        {"inputSchema",
         {{"type", "object"},
          {"properties",
           {{"tool_name", {{"type", "string"}}},
            {"input", {{"type", "object"}}},
            {"tool_use_id", {{"type", "string"}}}}},
          {"required", Json::array({"tool_name", "input"})}}}};
  }

  bool toolAllowed(const std::string &name) const {
    if (toolAllowlist.empty())
      return true;
    return std::find(toolAllowlist.begin(), toolAllowlist.end(), name) !=
           toolAllowlist.end();
  }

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
      Json tools = Json::array();
      for (auto &tool : catalog.listJson())
        if (toolAllowed(tool.value("name", std::string())))
          tools.push_back(tool);
      if (approvalHandlerForRequest())
        tools.push_back(approvalToolSpec());
      return Json{{"tools", tools}};
    });

    p.setMethod("tools/call", [this](const Json &params) -> Json {
      const std::string name = params.value("name", std::string());
      if (name == kApprovalToolName) {
        if (const auto handler = approvalHandlerForRequest()) {
          const Json args = params.value("arguments", Json::object());
          const Json input = args.value("input", Json::object());
          const bool allowed =
              handler(args.value("tool_name", std::string()), input,
                      args.value("tool_use_id", std::string()));
          const Json decision =
              allowed ? Json{{"behavior", "allow"}, {"updatedInput", input}}
                      : Json{{"behavior", "deny"},
                             {"message", "The user rejected this tool."}};
          return Json{
              {"content", {{{"type", "text"}, {"text", decision.dump()}}}},
              {"isError", false}};
        }
      }
      if (!catalog.has(name) || !toolAllowed(name)) {
        throw Error{
            PhJsonRpcPeer::kMethodNotFound, "unknown tool: " + name, {}};
      }
      const Json args =
          params.contains("arguments") ? params["arguments"] : Json::object();

      ToolCallHandler handler;
      if (!currentAgent.empty()) {
        std::lock_guard lock(approvalMutex);
        if (const auto it = toolCallHandlers.find(currentAgent);
            it != toolCallHandlers.end())
          handler = it->second;
        else if (!approvalHandlers.contains(currentAgent))
          throw Error{PhJsonRpcPeer::kInvalidRequest,
                      "agent is no longer registered",
                      {}};
      }
      const auto execute = [&] { return callTool(name, args); };
      return handler ? handler(name, args, execute) : execute();
    });
  }

  PhJsonRpcPeer::Json callTool(const std::string &name,
                               const PhJsonRpcPeer::Json &args) {
    using Json = PhJsonRpcPeer::Json;

    // Run the tool through the dispatcher so it executes on the owning
    // thread.
    Json result;
    std::exception_ptr error;
    dispatcher([&] {
      try {
        result = catalog.call(name, args);
      } catch (...) {
        error = std::current_exception();
      }
    });

    // Tool execution failures are reported in-band (isError), not as protocol
    // errors, per MCP.
    if (error) {
      try {
        std::rethrow_exception(error);
      } catch (const std::exception &e) {
        return Json{{"content", {{{"type", "text"}, {"text", e.what()}}}},
                    {"isError", true}};
      }
    }
    // A tool may return ready-made MCP content blocks (e.g. image data);
    // pass them through. Otherwise the plain result is rendered as text.
    if (result.is_object() && result.contains("content") &&
        result["content"].is_array())
      return Json{{"content", result["content"]}, {"isError", false}};
    return Json{{"content", {{{"type", "text"}, {"text", result.dump()}}}},
                {"isError", false}};
  }

  void stopHttp() {
    if (httpServer) {
      httpServer->stop();
      httpServer.reset();
    }
    httpPeer.reset();
  }

  void stopStream() {
    if (streamPeer) {
      streamPeer->stop();
      streamPeer.reset();
    }
  }
};

PhMcpServer::PhMcpServer() : _impl(std::make_unique<Impl>()) {}

PhMcpServer::~PhMcpServer() { stop(); }

bool PhMcpServer::initialize() {
  if (_impl->initialized)
    return false;
  _impl->catalog.installReflectionTools();
  _impl->catalog.installCommandTools();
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

void PhMcpServer::setDispatcher(
    std::function<void(std::function<void()>)> dispatcher) {
  if (dispatcher)
    _impl->dispatcher = std::move(dispatcher);
}

void PhMcpServer::setAuthToken(const std::string &token) {
  _impl->authToken = token;
}

const std::string &PhMcpServer::authToken() const { return _impl->authToken; }

void PhMcpServer::setApprovalHandler(const std::string &agent,
                                     ApprovalHandler handler) {
  std::lock_guard lock(_impl->approvalMutex);
  if (handler)
    _impl->approvalHandlers[agent] = std::move(handler);
  else
    _impl->approvalHandlers.erase(agent);
}

void PhMcpServer::setToolCallHandler(const std::string &agent,
                                     ToolCallHandler handler) {
  std::lock_guard lock(_impl->approvalMutex);
  if (handler)
    _impl->toolCallHandlers[agent] = std::move(handler);
  else
    _impl->toolCallHandlers.erase(agent);
}

void PhMcpServer::setToolAllowlist(const std::vector<std::string> &tools) {
  _impl->toolAllowlist = tools;
}

void PhMcpServer::serve(std::unique_ptr<PhRpcTransport> transport) {
  _impl->stopStream();
  _impl->streamPeer = std::make_unique<PhJsonRpcPeer>(std::move(transport));
  _impl->installProtocol(*_impl->streamPeer);
  _impl->streamPeer->start();
}

void PhMcpServer::serveStdio() { serve(std::make_unique<PhStdioTransport>()); }

bool PhMcpServer::serveHttp(uint16_t port, const std::string &host) {
  _impl->stopHttp();

  _impl->httpPeer = std::make_unique<PhJsonRpcPeer>(); // dispatch-only
  _impl->installProtocol(*_impl->httpPeer);

  _impl->httpServer = std::make_unique<PhHttpServer>();
  _impl->httpServer->post(
      "/mcp", [this](const PhHttpServer::Request &req, PhHttpServer::Reply &r) {
        if (!_impl->authToken.empty() &&
            req.header("Authorization") != "Bearer " + _impl->authToken) {
          r.set(401, "{\"error\":\"unauthorized\"}", "application/json");
          return;
        }
        currentAgent = req.header(kAgentHeader);
        const std::string response = _impl->httpPeer->handleMessage(req.body);
        currentAgent.clear();
        // Notifications produce no response body.
        r.set(response.empty() ? 202 : 200, response, "application/json");
      });

  const PhIpAddress address =
      PhIpAddress::fromString(host).value_or(PhIpAddress::loopback());
  if (!_impl->httpServer->start(PhEndpoint(address, port))) {
    _impl->stopHttp();
    return false;
  }
  return true;
}

void PhMcpServer::stop() {
  _impl->stopStream();
  _impl->stopHttp();
}

bool PhMcpServer::isServing() const {
  return _impl->streamPeer != nullptr || _impl->httpServer != nullptr;
}

void PhMcpServer::wait() {
  if (_impl->streamPeer)
    _impl->streamPeer->wait();
}

uint16_t PhMcpServer::httpPort() const {
  return _impl->httpServer ? _impl->httpServer->port() : 0;
}

PH_REGISTRATION {
  PhType<PhMcpServer>("McpServer")
      .module("AI")
      .base_class<PhSubsystem>()
      .method("setServerInfo", &PhMcpServer::setServerInfo)
      .params({"name", "version"})
      .method("setAuthToken", &PhMcpServer::setAuthToken)
      .params({"token"})
      .meta(PhMeta::Internal, true)
      .method("setToolAllowlist", &PhMcpServer::setToolAllowlist)
      .params({"tools"})
      .meta(PhMeta::Internal, true)
      .method("serveHttp", &PhMcpServer::serveHttp)
      .params({"port", "host"})
      .meta(PhMeta::Internal, true)
      .method("stop", &PhMcpServer::stop)
      .meta(PhMeta::Internal, true)
      .method("isServing", &PhMcpServer::isServing)
      .method("httpPort", &PhMcpServer::httpPort);
}
