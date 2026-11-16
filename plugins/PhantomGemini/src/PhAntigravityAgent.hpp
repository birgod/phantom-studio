#pragma once

#include <ai/PhCliAgent.hpp>

#include <string>

// The Antigravity CLI (`agy`) driven over stream-json, one process per turn
// that resumes the conversation with --conversation. It reads its MCP servers
// from plugin folders, so each conversation gets a private folder in the temp
// directory holding the engine's server. Phantom's tools are approved as their
// MCP calls arrive. Text only: no images or documents on its input.
class PhAntigravityAgent : public PhCliAgent {
public:
  static constexpr const char *kProgram = "agy";

  PhAntigravityAgent();
  ~PhAntigravityAgent() override;

  using PhAgentBackend::runTurn;
  void runTurn(const PhAgentTurn &turn, const EventCallback &callback) override;
  void reset() override;

  nlohmann::json saveState() const override;
  void restoreState(const nlohmann::json &state) override;

private:
  void clearContext();

  std::string _sessionId; // --conversation
  std::string _contextId; // the MCP plugin folder
  int _outputTokens = 0;  // the conversation's so far
  int _contextTokens = 0;
};
