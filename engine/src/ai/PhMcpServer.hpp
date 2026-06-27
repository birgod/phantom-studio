#pragma once

#include "PhApi.hpp"
#include "PhSubsystem.hpp"
#include <memory>
#include <string>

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

  // Begin serving MCP over a transport (takes ownership); starts the reader
  // loop on a background thread. Replaces any current session.
  void serve(std::unique_ptr<PhRpcTransport> transport);
  // Convenience: serve MCP over stdin/stdout (for being launched as a child).
  void serveStdio();
  void stop();
  bool isServing() const;
};
