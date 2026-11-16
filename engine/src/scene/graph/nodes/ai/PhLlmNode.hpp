#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>

// Runs a prompt through the model wired into `model` (a plugin's model node:
// Claude, OpenAI, Llama, ...) when executed. The blocking call runs off the
// graph thread via PhAsyncGraphNode. Inputs: "trigger" (exec), "prompt",
// "system", "model". Outputs: "response", "error", "done" and "failed" (exec).
// With no model wired, it says so on `error` and fires `failed`.
class PH_API PhLlmNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLlmNode();
  ~PhLlmNode() override;

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
