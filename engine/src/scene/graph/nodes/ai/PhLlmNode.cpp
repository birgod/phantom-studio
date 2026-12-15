#include "scene/graph/nodes/ai/PhLlmNode.hpp"

#include "ai/PhAiTypes.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/nodes/ai/PhChatModelNode.hpp"

#include <cstdint>

struct PhLlmNode::Impl {
  // Authoring properties (graph thread).
  std::string prompt;
  std::string system;

  // Snapshot taken in prepareJob(), read by runRequest() on the worker.
  std::string jobPrompt;
  std::string jobSystem;
  std::shared_ptr<PhChatModel> jobModel;
  std::string jobError; // why there is no model

  // Result written by runRequest(), moved to published fields in
  // publishResult().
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

PhLlmNode::~PhLlmNode() { onStop(); }

const std::string &PhLlmNode::prompt() const { return _impl->prompt; }
void PhLlmNode::setPrompt(const std::string &prompt) {
  if (_impl->prompt == prompt)
    return;
  _impl->prompt = prompt;
  syncHoles({_impl->prompt, _impl->system});
  notifyPropertyChanged("prompt");
}

const std::string &PhLlmNode::system() const { return _impl->system; }
void PhLlmNode::setSystem(const std::string &system) {
  if (_impl->system == system)
    return;
  _impl->system = system;
  syncHoles({_impl->prompt, _impl->system});
  notifyPropertyChanged("system");
}

void PhLlmNode::onAsyncReset() {
  _impl->response.clear();
  _impl->error.clear();
}

bool PhLlmNode::prepareJob() {
  if (!detectTrigger(findInput("trigger")->value()))
    return false;

  _impl->jobPrompt = textOr("prompt", _impl->prompt);
  _impl->jobSystem = textOr("system", _impl->system);
  _impl->jobModel = phTakeChatModel(*this, _impl->jobError);
  return true;
}

PhRequestOutcome PhLlmNode::runRequest() {
  _impl->resultText.clear();
  _impl->resultError.clear();

  if (!_impl->jobModel) {
    _impl->resultError = _impl->jobError;
    return PhRequestOutcome::Failed;
  }

  PhAiRequest request;
  request.stop = stopToken();
  if (!_impl->jobSystem.empty())
    request.messages.push_back({PhAiRole::System, _impl->jobSystem});
  request.messages.push_back({PhAiRole::User, _impl->jobPrompt});

  const PhAiResponse response = _impl->jobModel->complete(request);
  if (!response.ok) {
    _impl->resultError = response.errorMessage.empty() ? "request failed"
                                                       : response.errorMessage;
    return PhRequestOutcome::TryAgain;
  }
  _impl->resultText = response.message.content;
  return PhRequestOutcome::Done;
}

void PhLlmNode::publishResult() {
  _impl->jobModel.reset();
  _impl->response = _impl->resultText;
  _impl->error = _impl->resultError;
  if (!_impl->error.empty())
    ++_impl->failedPulse;
  else
    ++_impl->donePulse;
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
      .base_class<PhRequestGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "Runs `prompt` through the model wired into `model`.")
      .property("prompt", &PhLlmNode::prompt, &PhLlmNode::setPrompt)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::TextTemplate, true)
      .meta(PhMeta::Description,
            "What to ask, unless the prompt input has any. {{name}} is the "
            "value of an input of that name, {{order.items[0]}} a part of "
            "one.")
      .property("system", &PhLlmNode::system, &PhLlmNode::setSystem)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::TextTemplate, true)
      .meta(PhMeta::Description,
            "How the model should behave, unless the system input has any. "
            "May have {{name}} in it.");
}
