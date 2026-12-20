#include "graph/nodes/ai/PhChatModelNode.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiOptions.hpp"
#include "ai/PhAiServer.hpp"
#include "graph/PhGraphRepublisher.hpp"
#include "reflection/PhMeta.hpp"

#include <algorithm>

PhChatModelNode::PhChatModelNode() {
  setName("Model");
  // Nothing to run: it is read when something runs on it.
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addOutput("model", "chatModel");
}

PhChatModelNode *phWiredChatModel(const PhGraphNode &node,
                                  const std::string &input) {
  return dynamic_cast<PhChatModelNode *>(node.wiredInto(input));
}

std::shared_ptr<PhChatModel> phTakeChatModel(const PhGraphNode &node,
                                             std::string &error) {
  error.clear();
  if (const PhChatModelNode *wired = phWiredChatModel(node))
    return wired->chatModel(error);
  error = "no model: wire a model node (Claude, OpenAI, Gemini, Llama, ...) "
          "into `model`";
  return nullptr;
}

PhProviderChatModelNode::PhProviderChatModelNode(std::string provider)
    : _provider(std::move(provider)) {}

void PhProviderChatModelNode::setModel(const std::string &model) {
  if (_settings.model == model)
    return;
  _settings.model = model;
  notifyPropertyChanged("model");
}

void PhProviderChatModelNode::setTemperature(float temperature) {
  temperature = std::clamp(temperature, 0.0f, 2.0f);
  if (_settings.temperature == temperature)
    return;
  _settings.temperature = temperature;
  notifyPropertyChanged("temperature");
}

void PhProviderChatModelNode::setMaxTokens(int maxTokens) {
  maxTokens = std::max(0, maxTokens);
  if (_settings.maxTokens == maxTokens)
    return;
  _settings.maxTokens = maxTokens;
  notifyPropertyChanged("maxTokens");
}

std::string PhProviderChatModelNode::modelOptions() const {
  return phAiModelOptions(_provider, _settings.model,
                          phGraphRepublisher(*this));
}

std::shared_ptr<PhChatModel>
PhProviderChatModelNode::chatModel(std::string &error) const {
  auto *server = PhEngine::instance().findSubsystem<PhAiServer>();
  auto provider = server ? server->findProvider(_provider) : nullptr;
  if (!provider) {
    error = name() + ": " + _provider + " is not available here";
    return nullptr;
  }
  return phChatModel(std::move(provider), _settings);
}

PH_REGISTRATION {
  PhType<PhChatModelNode>("ChatModelNode")
      .module("Graph")
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "A conversation model, for an LLM, Vision or Agent node's "
                 "`model`.");
  PhType<PhProviderChatModelNode>("ProviderChatModelNode")
      .module("Graph")
      .base_class<PhChatModelNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "A registered AI provider's model, for an LLM, Vision or "
                 "Agent node's `model`.");
}
