#pragma once

#include "PhAgentSession.hpp" // PhAgentEvent
#include "PhApi.hpp"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

class PhProcess;

// Engine-side, Qt-free Claude Code driver. Runs a persistent `claude` process
// in stream-json mode over PhProcess and drives it synchronously: runTurn()
// writes one user message and blocks reading events until the turn's result,
// reporting them through the same PhAgentEvent callback as PhAgentSession.
// Meant to be called on a worker thread (PhAgentNode). Claude Code runs its own
// loop and executes tools via Phantom's MCP server (setMcpUrl).
class PH_API PhCliAgent {
public:
  using EventCallback = std::function<void(const PhAgentEvent &)>;

  PhCliAgent();
  ~PhCliAgent();

  PhCliAgent(const PhCliAgent &) = delete;
  PhCliAgent &operator=(const PhCliAgent &) = delete;

  void setMcpUrl(const std::string &url) { _mcpUrl = url; }
  void setModel(const std::string &model) { _model = model; }
  // Override the CLI program (default "claude"); used by tests with a stub.
  void setProgram(const std::string &program) { _program = program; }
  // false (default): drop ANTHROPIC_API_KEY so Claude Code uses its own login.
  void setUseApiKey(bool useApiKey) { _useApiKey = useApiKey; }

  void runTurn(const std::string &userMessage, const EventCallback &callback);
  void reset(); // end the conversation; next runTurn starts a fresh process

private:
  bool ensureProcess();

  std::unique_ptr<PhProcess> _proc;
  std::string _program = "claude";
  std::string _mcpUrl = "http://127.0.0.1:8765/mcp";
  std::string _model;
  std::string _mcpConfigPath;
  std::unordered_map<std::string, std::string> _toolNames;
  bool _useApiKey = false;
};
