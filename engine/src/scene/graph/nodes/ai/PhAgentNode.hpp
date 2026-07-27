#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include <memory>
#include <string>

// An autonomous agent in the graph: when its exec trigger fires it snapshots
// the prompt input and runs a full tool-use turn (PhAgentSession over
// PhAiServer + the MCP tool catalog) on a worker thread, letting the model
// inspect and edit scenes via tools without any UI. Outputs the final assistant
// text and any error. Tools run auto-approved (no interactive gate) since this
// is headless/autonomous.
class PH_API PhAgentNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAgentNode();
  ~PhAgentNode() override;

  const std::string &provider() const; // empty = default provider
  void setProvider(const std::string &provider);
  const std::string &model() const;
  void setModel(const std::string &model);
  const std::string &systemPrompt() const;
  void setSystemPrompt(const std::string &prompt);
  int maxIterations() const;
  void setMaxIterations(int maxIterations);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
