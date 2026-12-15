#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhRequestGraphNode.hpp"

#include <memory>
#include <string>

// Runs a prompt through the model wired into `model` (a plugin's model node:
// Claude, OpenAI, Llama, ...) when executed. The blocking call runs off the
// graph thread. `prompt` and `system` may have holes ({{order.name}}), each an
// input of its name. Inputs: "trigger" (exec), "prompt" and "system" (each in
// place of its property while it has any), "model". Outputs: "response",
// "error", "done" and "failed" (exec). With no model wired, it says so on
// `error` and fires `failed`.
class PH_API PhLlmNode : public PhRequestGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLlmNode();
  ~PhLlmNode() override;

  const std::string &prompt() const;
  void setPrompt(const std::string &prompt);
  const std::string &system() const;
  void setSystem(const std::string &system);

protected:
  bool prepareJob() override;
  PhRequestOutcome runRequest() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
