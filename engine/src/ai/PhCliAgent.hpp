#pragma once

#include "PhAgentBackend.hpp"
#include "PhAiProvider.hpp"
#include "PhApi.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class PhProcess;
class PhMcpServer;

// Engine-side, Qt-free CLI agent driver. Supports Claude Code stream-json,
// Codex exec JSONL, and Antigravity stream-json, reporting all through
// PhAgentEvent. Meant to be called on a worker thread.
class PH_API PhCliAgent : public PhAgentBackend {
public:
  PhCliAgent();
  ~PhCliAgent() override;

  PhCliAgent(const PhCliAgent &) = delete;
  PhCliAgent &operator=(const PhCliAgent &) = delete;

  void setConfig(const PhCliAgentConfig &config);
  // Override the CLI program; used by tests with a stub.
  void setProgram(const std::string &program) { _config.program = program; }
  // false (default): drop ANTHROPIC_API_KEY so Claude Code uses its own login.
  void setUseApiKey(bool useApiKey) { _config.useApiKey = useApiKey; }
  // The server the CLI reaches the engine's tools through. Null (default)
  // uses the engine's own PhMcpServer, serving HTTP on demand.
  void setMcpServer(PhMcpServer *server) { _mcpServer = server; }
  // Claude Code files its sessions under the directory it runs in, so a
  // conversation can only be resumed from the same one.
  void setWorkingDirectory(const std::string &directory) {
    _workingDirectory = directory;
  }

  void setModel(const std::string &model) override { _model = model; }
  void setSystemPrompt(const std::string &prompt) override {
    _systemPrompt = prompt;
  }
  // CLI backends share the same callback for Phantom tool approval.
  void setApprovalCallback(ApprovalCallback callback) override;

  bool acceptsDocuments() const override {
    return _config.protocol == PhCliAgentConfig::Protocol::ClaudeStreamJson;
  }

  using PhAgentBackend::runTurn;
  void runTurn(const PhAgentTurn &turn, const EventCallback &callback) override;
  void cancel() override;
  void reset() override;

  nlohmann::json saveState() const override;
  void restoreState(const nlohmann::json &state) override;

private:
  PhMcpServer *mcpServer() const;
  void registerApproval(PhMcpServer &server);
  void registerToolCalls(const EventCallback &emit);
  void clearAntigravityContext();
  bool prepareMcpServer();
  bool ensureClaudeProcess();
  bool startProcess(
      const std::vector<std::string> &args,
      const std::vector<std::string> &envUnset = {},
      const std::vector<std::pair<std::string, std::string>> &envSet = {});
  void stopProcess();
  void runClaudeTurn(const PhAgentTurn &turn, const EventCallback &callback);
  void runCodexTurn(const std::string &userMessage,
                    const EventCallback &callback);
  void runAntigravityTurn(const std::string &userMessage,
                          const EventCallback &callback);

  mutable std::mutex _procMutex; // guards _proc against cancel()
  std::shared_ptr<PhProcess> _proc;
  std::shared_ptr<std::atomic<bool>> _toolCallsActive;
  std::atomic<bool> _cancelled{false};
  PhCliAgentConfig _config;
  PhMcpServer *_mcpServer = nullptr;
  std::string _workingDirectory;
  std::string _model;
  std::string _systemPrompt;
  std::string _launchedModel;
  std::string _launchedSystemPrompt;
  ApprovalCallback _approval;
  std::string _agentToken; // names this agent to PhMcpServer
  std::string _mcpConfigPath;
  std::string _sessionId; // Claude --resume / AGY --conversation
  std::string _antigravityContextId;
  int _antigravityOutputTokens = 0;
  int _antigravityContextTokens = 0;
  std::unordered_map<std::string, std::string> _toolNames;
};
