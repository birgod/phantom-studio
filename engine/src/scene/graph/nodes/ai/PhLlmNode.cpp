#include "scene/graph/nodes/ai/PhLlmNode.hpp"

#include "ai/PhAiTypes.hpp"
#include "ai/PhStructuredOutput.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/nodes/ai/PhChatModelNode.hpp"
#include "scene/graph/nodes/ai/PhConversationMemoryNode.hpp"
#include "serialization/PhJsonSchema.hpp"

#include <cstdint>

struct PhLlmNode::Impl {
  // Authoring properties (graph thread).
  std::string prompt;
  std::string system;
  std::string schema;

  // Snapshot taken in prepareJob(), read by runRequest() on the worker.
  std::string jobPrompt;
  std::string jobSystem;
  PhArchive jobSchema; // null: a reply in words
  std::shared_ptr<PhConversationMemory> jobMemory;
  std::shared_ptr<PhChatModel> jobModel;
  std::string jobError; // why there is no model

  // Result written by runRequest(), moved to published fields in
  // publishResult().
  std::string resultText;
  PhArchive resultData;
  std::string resultError;

  // Published outputs (graph thread), emitted every tick.
  std::string response;
  PhVariant data;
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
  addInput("conversation", PhConversationMemoryNode::kLinkType);
  addOutput("response", "string");
  addOutput("data", "json");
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

const std::string &PhLlmNode::schema() const { return _impl->schema; }
void PhLlmNode::setSchema(const std::string &schema) {
  if (_impl->schema == schema)
    return;
  _impl->schema = schema;
  notifyPropertyChanged("schema");
}

PhDiagnostic PhLlmNode::status() const {
  if (const auto trimmed = _impl->schema.find_first_not_of(" \t\r\n");
      trimmed != std::string::npos)
    if (std::string error = phJsonSchemaError(_impl->schema); !error.empty())
      return PhDiagnostic::error(error);
  return PhDiagnostic::ok({});
}

void PhLlmNode::onAsyncReset() {
  _impl->data = PhVariant();
  _impl->response.clear();
  _impl->error.clear();
}

bool PhLlmNode::prepareJob() {
  if (!detectTrigger(findInput("trigger")->value()))
    return false;

  _impl->jobPrompt = textOr("prompt", _impl->prompt);
  _impl->jobSystem = textOr("system", _impl->system);
  _impl->jobModel = phTakeChatModel(*this, _impl->jobError);
  std::string memoryError;
  _impl->jobMemory = phTakeConversation(*this, memoryError, stopToken());
  if (!memoryError.empty()) {
    _impl->jobError = memoryError;
    _impl->jobModel.reset();
  }
  _impl->jobSchema = PhArchive();
  if (_impl->schema.find_first_not_of(" \t\r\n") != std::string::npos) {
    if (std::string error = phJsonSchemaError(_impl->schema); !error.empty()) {
      _impl->jobError = error;
      _impl->jobModel.reset();
    } else {
      _impl->jobSchema = PhArchive::fromJson(_impl->schema);
    }
  }
  return true;
}

PhRequestOutcome PhLlmNode::runRequest() {
  _impl->resultText.clear();
  _impl->resultData = PhArchive();
  _impl->resultError.clear();

  if (!_impl->jobModel) {
    _impl->resultError = _impl->jobError;
    return PhRequestOutcome::Failed;
  }

  PhAiRequest request;
  request.stop = stopToken();
  if (!_impl->jobSystem.empty())
    request.messages.push_back({PhAiRole::System, _impl->jobSystem});
  if (const auto &memory = _impl->jobMemory) {
    try {
      for (auto &message : memory->load())
        request.messages.push_back(std::move(message));
    } catch (const std::exception &e) {
      _impl->resultError =
          std::string("could not read the conversation: ") + e.what();
      return PhRequestOutcome::TryAgain;
    }
  }
  request.messages.push_back({PhAiRole::User, _impl->jobPrompt});

  PhRequestOutcome outcome = PhRequestOutcome::Done;
  if (_impl->jobSchema.isObject()) {
    PhShapedReply reply = phCompleteShaped(*_impl->jobModel, std::move(request),
                                           _impl->jobSchema);
    _impl->resultText = reply.text;
    if (reply.ok) {
      _impl->resultData = std::move(reply.value);
    } else {
      _impl->resultError = reply.error;
      // Out of shape after being asked again is the model's answer; a
      // service that did not answer may yet.
      return reply.requestFailed ? PhRequestOutcome::TryAgain
                                 : PhRequestOutcome::Failed;
    }
  } else {
    const PhAiResponse response = _impl->jobModel->complete(request);
    if (!response.ok) {
      _impl->resultError = response.errorMessage.empty()
                               ? "request failed"
                               : response.errorMessage;
      return PhRequestOutcome::TryAgain;
    }
    _impl->resultText = response.message.content;
  }

  if (_impl->jobMemory)
    try {
      _impl->jobMemory->add(_impl->jobPrompt, _impl->resultText);
    } catch (const std::exception &e) {
      _impl->resultError =
          std::string("could not keep the conversation: ") + e.what();
      outcome = PhRequestOutcome::Failed;
    }
  return outcome;
}

void PhLlmNode::publishResult() {
  _impl->jobModel.reset();
  _impl->jobMemory.reset();
  _impl->response = _impl->resultText;
  _impl->data = _impl->resultData.toVariant();
  _impl->error = _impl->resultError;
  if (!_impl->error.empty())
    ++_impl->failedPulse;
  else
    ++_impl->donePulse;
}

void PhLlmNode::onProcessTick() {
  if (auto *out = findOutput("response"))
    out->setValue(PhVariant(_impl->response));
  if (auto *out = findOutput("data"))
    out->setValue(_impl->data);
  if (auto *out = findOutput("error"))
    out->setValue(PhVariant(_impl->error));
  if (auto *out = findOutput("done"); out && _impl->donePulse > 0)
    out->setValue(_impl->donePulse);
  if (auto *out = findOutput("failed"); out && _impl->failedPulse > 0)
    out->setValue(_impl->failedPulse);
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
            "May have {{name}} in it.")
      .property("schema", &PhLlmNode::schema, &PhLlmNode::setSchema)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "The shape of the reply, a JSON Schema ({\"type\": \"object\", "
            "\"properties\": {...}, \"required\": [...]}). The reply is "
            "checked against it, asked again when it does not fit, and is on "
            "`data`. Empty: a reply in words.")
      .readonly_property("status", &PhLlmNode::status)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Whether the schema can be used.");
}
