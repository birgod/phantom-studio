#include "scene/graph/nodes/ai/PhLlmNode.hpp"

#include "ai/PhAiTypes.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/ai/PhChatModelNode.hpp"

#include <cstdint>

struct PhLlmNode::Impl {
  // Snapshot taken in prepareJob(), consumed by runJob() on the worker.
  std::string jobPrompt;
  std::string jobSystem;
  std::shared_ptr<PhChatModel> jobModel;
  std::string jobError; // why there is no model

  // Result written by runJob(), moved to published fields in publishResult().
  std::string resultText;
  std::string resultError;

  // Published outputs (graph thread), emitted every tick.
  std::string response;
  std::string error;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhLlmNode::PhLlmNode() : _impl(std::make_unique<Impl>()) {
  setName("LLM");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("prompt", "string");
  addInput("system", "string");
  addInput("model", "chatModel");
  addOutput("response", "string");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhLlmNode::~PhLlmNode() = default;

void PhLlmNode::onAsyncReset() {
  _impl->response.clear();
  _impl->error.clear();
}

bool PhLlmNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  _impl->jobPrompt = ins.size() > 1 ? ins[1]->value().toString() : "";
  _impl->jobSystem = ins.size() > 2 ? ins[2]->value().toString() : "";
  _impl->jobModel = phTakeChatModel(*this, _impl->jobError);
  return true;
}

void PhLlmNode::runJob() {
  _impl->resultText.clear();
  _impl->resultError.clear();

  if (!_impl->jobModel) {
    _impl->resultError = _impl->jobError;
    return;
  }

  PhAiRequest request;
  if (!_impl->jobSystem.empty())
    request.messages.push_back({PhAiRole::System, _impl->jobSystem});
  request.messages.push_back({PhAiRole::User, _impl->jobPrompt});

  const PhAiResponse response = _impl->jobModel->complete(request);
  _impl->jobModel.reset();
  if (response.ok)
    _impl->resultText = response.message.content;
  else
    _impl->resultError = response.errorMessage.empty() ? "request failed"
                                                       : response.errorMessage;
}

void PhLlmNode::publishResult() {
  _impl->response = _impl->resultText;
  _impl->error = _impl->resultError;
  ++_impl->donePulse;
  if (!_impl->error.empty())
    ++_impl->failedPulse;
}

void PhLlmNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(_impl->response));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->error));
  if (outs.size() > 2 && _impl->donePulse > 0)
    outs[2]->setValue(_impl->donePulse);
  if (outs.size() > 3 && _impl->failedPulse > 0)
    outs[3]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhLlmNode>("LlmNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "Runs `prompt` through the model wired into `model`.");
}
