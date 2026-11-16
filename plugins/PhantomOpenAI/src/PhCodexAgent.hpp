#pragma once

#include <ai/PhCliAgent.hpp>

// Codex driven over `codex exec --json`, one process per turn. It keeps no
// conversation between turns (--ephemeral), so a reloaded session shows its
// transcript without the model having seen it. Phantom's tools are approved
// as their MCP calls arrive, since Codex has no prompt to route.
class PhCodexAgent : public PhCliAgent {
public:
  static constexpr const char *kProgram = "codex";

  PhCodexAgent();

  using PhAgentBackend::runTurn;
  void runTurn(const PhAgentTurn &turn, const EventCallback &callback) override;
  void reset() override { stopProcess(); }

  nlohmann::json saveState() const override { return nullptr; }
  void restoreState(const nlohmann::json &) override {}
};
