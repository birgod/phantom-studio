#include "ai/PhMcpServer.hpp"

#include "PhEngine.hpp"
#include "ai/PhMcpSettings.hpp"
#include "ai/PhToolCatalog.hpp"
#include "core/PhCallerStop.hpp"
#include "core/PhLog.hpp"
#include "core/PhVersion.hpp"
#include "network/PhHttpServer.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhJsonRpcPeer.hpp"
#include "network/PhReflectionRpc.hpp"
#include "network/PhStdioTransport.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <future>
#include <mutex>
#include <optional>
#include <stop_token>
#include <unordered_map>

namespace {
constexpr const char *kDefaultProtocolVersion = "2025-06-18";

// The agent named by the HTTP request being handled. JSON-RPC dispatch is
// synchronous on the request thread, so this is how a tool learns who asked.
thread_local std::string currentAgent;
} // namespace

struct PhMcpServer::Impl {
  PhToolCatalog catalog;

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
  PhMcpAccess access;

  // Set by serveFor(): whose settings apply, and what they started (an
  // agent's own ephemeral endpoint is not theirs to stop).
  std::optional<PhMcpHost> host;
  bool servedBySettings = false;
  // Calls waiting on the engine's thread give up when the endpoint stops.
  std::atomic<bool> stopping{false};
  // And those that wait on their own thread (PhMeta::Waits). A new one each
  // time it is served.
  std::stop_source httpCalls;
  std::stop_source streamCalls;

  bool initialized = false;

  std::mutex agentMutex;
  std::unordered_map<std::string, std::shared_ptr<const AgentHooks>> agents;

  // The hooks of the agent this request names; null for anonymous requests.
  // Throws when it names one that is gone.
  std::shared_ptr<const AgentHooks> agentForRequest() {
    if (currentAgent.empty())
      return nullptr;
    std::lock_guard lock(agentMutex);
    const auto it = agents.find(currentAgent);
    if (it == agents.end())
      throw PhJsonRpcPeer::Error{
          PhJsonRpcPeer::kInvalidRequest, "agent is no longer registered", {}};
    return it->second;
  }

  bool toolAllowed(const std::string &name) const {
    if (toolAllowlist.empty())
      return true;
    return std::find(toolAllowlist.begin(), toolAllowlist.end(), name) !=
           toolAllowlist.end();
  }

  // Whether an outside caller may make this call: looking always, a method
  // that changes something with actions, the rest (edits) with edits.
  bool accessAllows(const std::string &name,
                    const PhJsonRpcPeer::Json &args) const {
    if (catalog.isReadOnly(name, args))
      return true;
    if (name != "object_call")
      return access.edits;
    return access.actions &&
           (access.projects || !PhReflectionRpc::isProjectCall(args));
  }
  // Whether the tool can do anything an outside caller is allowed.
  bool accessLists(const std::string &name) const {
    return access.edits || name == "object_call" ||
           catalog.isReadOnly(name, PhJsonRpcPeer::Json::object());
  }

  // `gone` is asked when who calls cannot be answered any more.
  void installProtocol(PhJsonRpcPeer &p, const std::stop_token &gone) {
    using Json = PhJsonRpcPeer::Json;
    using Error = PhJsonRpcPeer::Error;

    p.setMethod("initialize", [](const Json &params) -> Json {
      const std::string version =
          params.value("protocolVersion", kDefaultProtocolVersion);
      return Json::object(
          {{"protocolVersion", version},
           {"capabilities", Json::object({{"tools", Json::object()}})},
           {"serverInfo", Json::object({{"name", "PhantomStudio"},
                                        {"version", PhVersion::version()}})}});
    });

    // Client handshake completion; nothing to do.
    p.setNotification("notifications/initialized", [](const Json &) {});

    p.setMethod("ping", [](const Json &) -> Json { return Json::object(); });

    p.setMethod("tools/list", [this](const Json &) -> Json {
      const auto agent = agentForRequest();
      Json tools = Json::array();
      if (agent)
        for (const auto &tool : agent->tools)
          tools.push(tool.spec);
      if (!agent || agent->catalog) {
        // Kept by name: a range-for over listJson().elements() would read a
        // temporary already gone.
        Json listed = catalog.listJson();
        for (auto &tool : listed.elements())
          if (const std::string name = tool.value("name", std::string());
              toolAllowed(name) && (agent || accessLists(name)))
            tools.push(std::move(tool));
      }
      return Json::object({{"tools", std::move(tools)}});
    });

    p.setMethod("tools/call", [this, gone](const Json &params) -> Json {
      const PhCallerStop called(gone);
      const std::string name = params.value("name", std::string());
      const Json args =
          params.has("arguments") ? params["arguments"] : Json::object();
      const auto agent = agentForRequest();
      std::function<Json()> execute;
      if (agent)
        for (const auto &tool : agent->tools)
          if (tool.spec.value("name", std::string()) == name) {
            execute = [&tool, &args] { return tool.call(args); };
            break;
          }
      if (!execute) {
        if ((agent && !agent->catalog) || !catalog.has(name) ||
            !toolAllowed(name))
          throw Error{
              PhJsonRpcPeer::kMethodNotFound, "unknown tool: " + name, {}};
        if (!agent && !accessAllows(name, args))
          return toolError("'" + name +
                           "' is not allowed here: this endpoint only lets a "
                           "caller look" +
                           (access.actions ? " and call methods that leave "
                                             "the project open as it is."
                                           : "."));
        execute = [&] { return callTool(name, args); };
      }
      return agent && agent->toolCall ? agent->toolCall(name, args, execute)
                                      : execute();
    });
  }

  PhJsonRpcPeer::Json callTool(const std::string &name,
                               const PhJsonRpcPeer::Json &args) {
    using Json = PhJsonRpcPeer::Json;

    // Run the tool through the dispatcher so it executes on the owning
    // thread. What the call shares lives on its own: a dispatcher that gave up
    // waiting (the endpoint stopping) may still run it later.
    struct Call {
      Json result;
      std::exception_ptr error;
    };
    auto call = std::make_shared<Call>();
    if (catalog.isForAnyThread(name, args)) {
      try {
        return toolResult(catalog.call(name, args));
      } catch (const std::exception &e) {
        return toolError(e.what());
      }
    }
    try {
      dispatcher([this, call, name, args] {
        try {
          call->result = catalog.call(name, args);
        } catch (...) {
          call->error = std::current_exception();
        }
      });
    } catch (const std::exception &e) {
      return toolError(e.what());
    }

    // Tool execution failures are reported in-band (isError), not as protocol
    // errors, per MCP.
    if (call->error) {
      try {
        std::rethrow_exception(call->error);
      } catch (const std::exception &e) {
        return toolError(e.what());
      }
    }
    return toolResult(call->result);
  }

  void stopHttp() {
    httpCalls.request_stop();
    if (httpServer) {
      httpServer->stop();
      httpServer.reset();
    }
    httpPeer.reset();
  }

  void stopStream() {
    streamCalls.request_stop();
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
  // Before the servers they listen to go: the first subsystem down is this.
  PhReflectionRpc::unwatchAll();
  _impl->initialized = false;
}

PhToolCatalog &PhMcpServer::catalog() { return _impl->catalog; }

void PhMcpServer::setDispatcher(
    std::function<void(std::function<void()>)> dispatcher) {
  if (dispatcher)
    _impl->dispatcher = std::move(dispatcher);
}

void PhMcpServer::setAccess(PhMcpAccess access) { _impl->access = access; }

void PhMcpServer::serveFor(PhMcpHost host) {
  _impl->host = host;
  // On the thread that steps the engine, which is where the scenes' owners
  // and the assets are edited; waited for, giving up when the endpoint stops.
  setDispatcher([this](std::function<void()> task) {
    auto done = std::make_shared<std::promise<void>>();
    auto finished = done->get_future();
    PhEngine::instance().post([task = std::move(task), done] {
      task();
      done->set_value();
    });
    while (finished.wait_for(std::chrono::milliseconds(100)) !=
           std::future_status::ready)
      if (_impl->stopping ||
          PhEngine::instance().state() == PhEngineState::Stopped)
        throw std::runtime_error("the engine is stopping");
  });
  applySettings();
}

void PhMcpServer::applySettings() {
  if (!_impl->host)
    return;
  const auto *settings = PhSettingsServer::section<PhMcpSettings>();
  if (!settings)
    return;
  const bool runtime = *_impl->host == PhMcpHost::Runtime;
  const bool wanted = runtime ? settings->inRuntime : settings->inEditor;
  const auto address = PhIpAddress::fromString(settings->address);
  // Unreadable ("localhost") is served on loopback, as serveHttp does.
  const bool loopback = !address || address->isLoopback();

  setAuthToken(settings->token);
  setToolAllowlist(settings->tools);
  setAccess(runtime ? PhMcpAccess{settings->runtimeActions,
                                  settings->runtimeEdits, false}
                    : PhMcpAccess{});

  const auto port = static_cast<uint16_t>(settings->port);
  if (!wanted) {
    if (_impl->servedBySettings)
      stop();
    _impl->servedBySettings = false;
    return;
  }
  if (!loopback && settings->token.empty()) {
    PH_LOG_ERROR("MCP server: not served on {}: off this machine it needs a "
                 "token (Settings > AI > MCP Server)",
                 settings->address);
    if (_impl->servedBySettings)
      stop();
    _impl->servedBySettings = false;
    return;
  }
  if (_impl->servedBySettings && httpPort() == port)
    return;
  if (serveHttp(port, settings->address)) {
    _impl->servedBySettings = true;
    PH_LOG_INFO("MCP server: http://{}:{}/mcp", settings->address, httpPort());
  } else {
    _impl->servedBySettings = false;
    PH_LOG_ERROR("MCP server: failed to bind {}:{}", settings->address, port);
  }
}

void PhMcpServer::setAuthToken(const std::string &token) {
  _impl->authToken = token;
}

const std::string &PhMcpServer::authToken() const { return _impl->authToken; }

void PhMcpServer::registerAgent(const std::string &agent, AgentHooks hooks) {
  std::lock_guard lock(_impl->agentMutex);
  _impl->agents[agent] = std::make_shared<const AgentHooks>(std::move(hooks));
}

PhJsonRpcPeer::Json PhMcpServer::toolResult(const PhJsonRpcPeer::Json &result) {
  using Json = PhJsonRpcPeer::Json;
  if (result.isObject() && result["content"].isArray())
    return Json::object({{"content", result["content"]}, {"isError", false}});
  return Json::object(
      {{"content", Json::array({Json::object(
                       {{"type", "text"}, {"text", result.toJson()}})})},
       {"isError", false}});
}

PhJsonRpcPeer::Json PhMcpServer::toolError(const std::string &message) {
  using Json = PhJsonRpcPeer::Json;
  return Json::object(
      {{"content",
        Json::array({Json::object({{"type", "text"}, {"text", message}})})},
       {"isError", true}});
}

void PhMcpServer::unregisterAgent(const std::string &agent) {
  std::lock_guard lock(_impl->agentMutex);
  _impl->agents.erase(agent);
}

void PhMcpServer::setToolAllowlist(const std::vector<std::string> &tools) {
  _impl->toolAllowlist = tools;
}

void PhMcpServer::serve(std::unique_ptr<PhRpcTransport> transport) {
  _impl->stopStream();
  _impl->streamPeer = std::make_unique<PhJsonRpcPeer>(std::move(transport));
  _impl->streamCalls = std::stop_source();
  _impl->installProtocol(*_impl->streamPeer, _impl->streamCalls.get_token());
  _impl->streamPeer->start();
}

void PhMcpServer::serveStdio() { serve(std::make_unique<PhStdioTransport>()); }

bool PhMcpServer::serveHttp(uint16_t port, const std::string &host) {
  _impl->stopping = true;
  _impl->stopHttp();
  _impl->stopping = false;

  _impl->httpPeer = std::make_unique<PhJsonRpcPeer>(); // dispatch-only
  _impl->httpCalls = std::stop_source();
  _impl->installProtocol(*_impl->httpPeer, _impl->httpCalls.get_token());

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
  _impl->stopping = true;
  _impl->stopStream();
  _impl->stopHttp();
  _impl->servedBySettings = false;
  _impl->stopping = false;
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
      .base<PhSubsystem>()
      .method("setAuthToken", &PhMcpServer::setAuthToken)
      .params({"token"})
      .meta(PhMeta::Internal)
      .method("setToolAllowlist", &PhMcpServer::setToolAllowlist)
      .params({"tools"})
      .meta(PhMeta::Internal)
      .method("serveHttp", &PhMcpServer::serveHttp)
      .params({"port", "host"})
      .meta(PhMeta::Internal)
      .method("stop", &PhMcpServer::stop)
      .meta(PhMeta::Internal)
      .method("isServing", &PhMcpServer::isServing)
      .method("httpPort", &PhMcpServer::httpPort);
}
