#pragma once

#include "PhApi.hpp"
#include "PhSubsystem.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

class PhToolCatalog;
class PhRpcTransport;

// Model Context Protocol server. Exposes the engine's PhToolCatalog to external
// AI tools (Claude Code / Codex / Gemini-cli) over a JSON-RPC transport. Built
// on PhJsonRpcPeer; stdio today, HTTP/SSE later. initialize() only prepares the
// catalog; serving is explicit so normal editor runs don't claim stdin.
class PH_API PhMcpServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMcpServer();
  ~PhMcpServer() override;

  PhMcpServer(const PhMcpServer &) = delete;
  PhMcpServer &operator=(const PhMcpServer &) = delete;

  bool initialize() override;
  void finalize() override;

  PhToolCatalog &catalog();

  void setServerInfo(const std::string &name, const std::string &version);

  // Require `Authorization: Bearer <token>` on HTTP requests. Empty (default)
  // disables auth (rely on the localhost bind). No effect on stdio.
  void setAuthToken(const std::string &token);
  const std::string &authToken() const;

  // Restrict which tools are listed and callable. Empty (default) exposes all
  // registered tools. Applies to every transport.
  void setToolAllowlist(const std::vector<std::string> &tools);

  // Set how tool handlers are executed. The editor passes a dispatcher that
  // marshals the call onto its GUI/runtime thread (and blocks until done) so
  // live-scene mutations stay on the owning thread. Default runs inline. The
  // dispatcher must run the task synchronously before returning.
  void setDispatcher(std::function<void(std::function<void()>)> dispatcher);

  // Where a CLI agent sends its permission prompts (Claude Code's
  // --permission-prompt-tool). Listed and callable only on HTTP requests whose
  // kAgentHeader names a registered handler, so other clients never see it.
  static constexpr const char *kApprovalToolName = "approve_tool_use";
  static constexpr const char *kAgentHeader = "X-Phantom-Agent";

  // True allows the tool. Runs on the HTTP thread rather than through the
  // dispatcher: it waits for a person, and the dispatcher's thread is the one
  // that person is clicking on.
  using ApprovalHandler = std::function<bool(const std::string &toolName,
                                             const nlohmann::json &input,
                                             const std::string &toolUseId)>;
  // A null handler removes the agent's registration.
  void setApprovalHandler(const std::string &agent, ApprovalHandler handler);

  // Intercept this agent's tools/call before dispatch (e.g. approval and
  // transcript events for a CLI without a permission-prompt protocol).
  // execute returns MCP content and must only be called synchronously.
  using ToolCallHandler = std::function<nlohmann::json(
      const std::string &, const nlohmann::json &,
      const std::function<nlohmann::json()> &execute)>;
  void setToolCallHandler(const std::string &agent, ToolCallHandler handler);

  // Begin serving MCP over a transport (takes ownership); starts the reader
  // loop on a background thread. Replaces any current stream session.
  void serve(std::unique_ptr<PhRpcTransport> transport);
  // Convenience: serve MCP over stdin/stdout (for being launched as a child).
  void serveStdio();
  // Serve MCP over HTTP (Streamable HTTP, POST /mcp). Hosts the server inside a
  // live process (e.g. the editor) so external tools operate the open project.
  // Returns false if the port could not be bound. Independent of serve().
  bool serveHttp(uint16_t port, const std::string &host = "127.0.0.1");
  void stop();
  bool isServing() const;

  // The bound HTTP port (resolves an ephemeral port 0 to the actual one), or 0
  // when not serving over HTTP.
  uint16_t httpPort() const;

  // Block the calling thread until the served transport closes (client
  // disconnect / stdin EOF). No-op if not serving.
  void wait();
};
