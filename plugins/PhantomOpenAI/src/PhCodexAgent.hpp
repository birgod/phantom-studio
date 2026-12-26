#pragma once

#include <ai/PhCliAgent.hpp>

#include <string>

// Codex driven over `codex exec --json`, one process per turn that picks the
// conversation up with `resume`. Phantom's tools are approved as their MCP
// calls arrive, since Codex has no prompt to route. Pictures go as files; it
// reads no documents.
class PhCodexAgent : public PhCliAgent {
public:
  static constexpr const char *kProgram = "codex";

  PhCodexAgent();

  using PhAgentBackend::runTurn;
  void runTurn(const PhAgentTurn &turn, const EventCallback &callback) override;
  void reset() override;

  PhArchive saveState() const override;
  void restoreState(const PhArchive &state) override;

private:
  void forgetConversation();

  std::string _sessionId; // resume
  // The system prompt the conversation has been given.
  std::string _instructed;
  int _inputTokens = 0; // the conversation's so far
  int _outputTokens = 0;
};
