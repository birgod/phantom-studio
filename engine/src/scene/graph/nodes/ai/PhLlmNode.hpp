#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include <memory>
#include <string>

// Runs a prompt through an AI provider (resolved from PhAiServer) when
// executed. The blocking provider call runs off the graph thread via
// PhAsyncGraphNode. Inputs: "trigger" (exec), "prompt", "system". Outputs:
// "response", "error", "done" and "failed" (exec).
class PH_API PhLlmNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLlmNode();
  ~PhLlmNode() override;

  // Provider name to use; empty selects PhAiServer's default provider.
  const std::string &provider() const;
  void setProvider(const std::string &provider);
  const std::string &model() const;
  void setModel(const std::string &model);
  // The dropdowns (options_method).
  std::string providerChoices() const;
  std::string modelChoices() const;
  float temperature() const;
  void setTemperature(float temperature);
  int maxTokens() const;
  void setMaxTokens(int maxTokens);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
