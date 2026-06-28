#pragma once

#include "PhAgentSession.hpp" // PhAgentEvent
#include "PhAiProvider.hpp"
#include "PhApi.hpp"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

class PhProcess;

// Engine-side, Qt-free CLI agent driver. Supports Claude Code stream-json,
// Codex exec JSONL, and Antigravity print mode, reporting all through the same
// PhAgentEvent callback as PhAgentSession. Meant to be called on a worker
// thread (PhAgentNode).
class PH_API PhCliAgent {
public:
  using EventCallback = std::function<void(const PhAgentEvent &)>;

  PhCliAgent();
  ~PhCliAgent();

  PhCliAgent(const PhCliAgent &) = delete;
  PhCliAgent &operator=(const PhCliAgent &) = delete;

  void setMcpUrl(const std::string &url) { _mcpUrl = url; }
  void setModel(const std::string &model) { _model = model; }
  void setConfig(const PhCliAgentConfig &config);
  // Override the CLI program (default "claude"); used by tests with a stub.
  void setProgram(const std::string &program) { _config.program = program; }
  // false (default): drop ANTHROPIC_API_KEY so Claude Code uses its own login.
  void setUseApiKey(bool useApiKey) { _config.useApiKey = useApiKey; }

  void runTurn(const std::string &userMessage, const EventCallback &callback);
  void reset(); // end the conversation; next runTurn starts a fresh process

private:
  bool ensureClaudeProcess();
  void runClaudeTurn(const std::string &userMessage,
                     const EventCallback &callback);
  void runCodexTurn(const std::string &userMessage,
                    const EventCallback &callback);
  void runAntigravityTurn(const std::string &userMessage,
                          const EventCallback &callback);

  std::unique_ptr<PhProcess> _proc;
  PhCliAgentConfig _config;
  std::string _mcpUrl = "http://127.0.0.1:8765/mcp";
  std::string _model;
  std::string _mcpConfigPath;
  std::unordered_map<std::string, std::string> _toolNames;
};
