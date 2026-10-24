#include "PhLlmNode.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhAiTypes.hpp"
#include "PhEngine.hpp"
#include "PhGraphAiChoices.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include <cstdint>

struct PhLlmNode::Impl {
  // Authoring properties (graph thread).
  std::string provider; // empty = default provider
  std::string model;
  float temperature = 1.0f;
  int maxTokens = 0;

  // Snapshot taken in prepareJob(), consumed by runJob() on the worker.
  std::string jobPrompt;
  std::string jobSystem;
  std::string jobProvider;
  std::string jobModel;
  float jobTemperature = 1.0f;
  int jobMaxTokens = 0;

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
  addOutput("response", "string");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhLlmNode::~PhLlmNode() = default;

const std::string &PhLlmNode::provider() const { return _impl->provider; }
void PhLlmNode::setProvider(const std::string &provider) {
  if (_impl->provider == provider)
    return;
  _impl->provider = provider;
  notifyPropertyChanged("provider");
}

const std::string &PhLlmNode::model() const { return _impl->model; }
void PhLlmNode::setModel(const std::string &model) {
  if (_impl->model == model)
    return;
  _impl->model = model;
  notifyPropertyChanged("model");
}

float PhLlmNode::temperature() const { return _impl->temperature; }
void PhLlmNode::setTemperature(float temperature) {
  if (_impl->temperature == temperature)
    return;
  _impl->temperature = temperature;
  notifyPropertyChanged("temperature");
}

int PhLlmNode::maxTokens() const { return _impl->maxTokens; }
void PhLlmNode::setMaxTokens(int maxTokens) {
  if (_impl->maxTokens == maxTokens)
    return;
  _impl->maxTokens = maxTokens;
  notifyPropertyChanged("maxTokens");
}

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
  _impl->jobProvider = _impl->provider;
  _impl->jobModel = _impl->model;
  _impl->jobTemperature = _impl->temperature;
  _impl->jobMaxTokens = _impl->maxTokens;
  return true;
}

void PhLlmNode::runJob() {
  _impl->resultText.clear();
  _impl->resultError.clear();

  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  if (!server) {
    _impl->resultError = "AI server unavailable";
    return;
  }
  PhAiProvider *provider = _impl->jobProvider.empty()
                               ? server->getDefaultProvider()
                               : server->getProvider(_impl->jobProvider);
  if (!provider) {
    _impl->resultError = "AI provider not found: " +
                         (_impl->jobProvider.empty() ? std::string("<default>")
                                                     : _impl->jobProvider);
    return;
  }

  PhAiRequest request;
  request.model = _impl->jobModel;
  request.temperature = _impl->jobTemperature;
  request.maxTokens = _impl->jobMaxTokens;
  if (!_impl->jobSystem.empty())
    request.messages.push_back({PhAiRole::System, _impl->jobSystem});
  request.messages.push_back({PhAiRole::User, _impl->jobPrompt});

  const PhAiResponse response = provider->complete(request);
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

std::string PhLlmNode::providerChoices() const {
  return phAiProviderChoices(PhAiNeed::Chat);
}

std::string PhLlmNode::modelChoices() const {
  return phGraphModelChoices(*this, _impl->provider, _impl->model);
}

PH_REGISTRATION {
  PhType<PhLlmNode>("LlmNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .method("providerChoices", &PhLlmNode::providerChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("modelChoices", &PhLlmNode::modelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "provider", [](const PhLlmNode &n) { return n.provider(); },
          [](PhLlmNode &n, const std::string &v) { n.setProvider(v); })
      .meta("options_method", "providerChoices")
      .property(
          "model", [](const PhLlmNode &n) { return n.model(); },
          [](PhLlmNode &n, const std::string &v) { n.setModel(v); })
      .meta("options_method", "modelChoices")
      .property(
          "temperature", [](const PhLlmNode &n) { return n.temperature(); },
          [](PhLlmNode &n, float v) { n.setTemperature(v); })
      .property(
          "maxTokens", [](const PhLlmNode &n) { return n.maxTokens(); },
          [](PhLlmNode &n, int v) { n.setMaxTokens(v); });
}
