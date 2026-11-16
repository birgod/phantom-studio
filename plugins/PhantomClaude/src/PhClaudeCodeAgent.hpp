#pragma once

#include <ai/PhCliAgent.hpp>

#include <string>
#include <unordered_map>

// Claude Code driven over stream-json. One process lives across turns (it
// holds the conversation); a change of model or system prompt starts a new
// one that picks the conversation up with --resume. Phantom's tool approvals
// reach the panel through Claude Code's --permission-prompt-tool, which this
// agent serves as a tool only its own requests see.
class PhClaudeCodeAgent : public PhCliAgent {
public:
  static constexpr const char *kProgram = "claude";

  PhClaudeCodeAgent();
  ~PhClaudeCodeAgent() override;

  void setApprovalCallback(ApprovalCallback callback) override;
  void setTools(PhAgentTools tools) override;
  bool acceptsDocuments() const override { return true; }

  using PhAgentBackend::runTurn;
  void runTurn(const PhAgentTurn &turn, const EventCallback &callback) override;
  void reset() override;

  nlohmann::json saveState() const override;
  void restoreState(const nlohmann::json &state) override;

private:
  bool ensureProcess();
  void registerTools();
  std::string toolsAtLaunch() const;

  std::string _launchedModel;
  std::string _launchedSystemPrompt;
  bool _launchedReplacing = false;
  std::string _mcpConfigPath;
  std::string _sessionId; // --resume
  std::unordered_map<std::string, std::string> _toolNames;
};
