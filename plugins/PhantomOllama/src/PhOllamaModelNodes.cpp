#include "PhOllamaModelNodes.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhOllamaProvider.hpp"

#include <algorithm>

namespace {
// The provider asked with what the node says on top of its settings.
class OllamaChatModel : public PhChatModel {
private:
  std::shared_ptr<PhOllamaProvider> _provider;
  PhChatSettings _settings;
  PhOllamaProtocol::Options _options;

public:
  OllamaChatModel(std::shared_ptr<PhOllamaProvider> provider,
                  PhChatSettings settings, PhOllamaProtocol::Options options)
      : _provider(std::move(provider)), _settings(std::move(settings)),
        _options(options) {}

  std::string name() const override { return _provider->name(); }
  std::string displayName() const override { return _provider->displayName(); }
  std::string model() const override { return _settings.model; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsStreaming() const override { return true; }
  bool supportsSchema() const override { return true; }

  PhAiResponse complete(const PhAiRequest &request,
                        const PhAiProvider::TokenCallback &onToken) override {
    PhAiRequest asked = request;
    asked.model = _settings.model;
    asked.temperature = _settings.temperature;
    asked.maxTokens = _settings.maxTokens;
    return _provider->chat(asked, _options, onToken);
  }
};
} // namespace

PhOllamaModelNode::PhOllamaModelNode() : PhProviderChatModelNode("ollama") {
  setName("Ollama Model");
  // Steady by default: a workflow asks the same question of every event.
  setTemperature(0.0f);
}

void PhOllamaModelNode::setThinking(bool thinking) {
  if (_options.thinking == thinking)
    return;
  _options.thinking = thinking;
  notifyPropertyChanged("thinking");
}

void PhOllamaModelNode::setContextLength(int tokens) {
  tokens = std::max(tokens, 0);
  if (_options.contextLength == tokens)
    return;
  _options.contextLength = tokens;
  notifyPropertyChanged("contextLength");
}

void PhOllamaModelNode::setKeepAliveMinutes(int minutes) {
  minutes = std::max(minutes, -1);
  if (_options.keepAliveMinutes == minutes)
    return;
  _options.keepAliveMinutes = minutes;
  notifyPropertyChanged("keepAliveMinutes");
}

std::shared_ptr<PhChatModel>
PhOllamaModelNode::chatModel(std::string &error) const {
  auto *server = PhEngine::getInstance().findSubsystem<PhAiServer>();
  auto ollama = std::dynamic_pointer_cast<PhOllamaProvider>(
      server ? server->getProvider(provider()) : nullptr);
  if (!ollama) {
    error = getName() + ": Ollama is not available here";
    return nullptr;
  }
  return std::make_shared<OllamaChatModel>(
      std::move(ollama), PhChatSettings{model(), temperature(), maxTokens()},
      _options);
}

PhOllamaEmbeddingNode::PhOllamaEmbeddingNode()
    : PhProviderEmbedderNode("ollama") {
  setName("Ollama Embedding");
}

PH_REGISTRATION {
  PhType<PhOllamaModelNode> model("OllamaModelNode");
  model.module("Ollama")
      .constructor<>()
      .base_class<PhProviderChatModelNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Ollama Model"))
      .type_meta(PhMeta::Description,
                 "A model Ollama runs (Settings > AI > Ollama says where): "
                 "wire `model` to an LLM, Vision or Agent node.");
  phRegisterChatModelName(model);
  phRegisterChatSampling(model);
  model
      .property(
          "thinking", [](const PhOllamaModelNode &n) { return n.thinking(); },
          [](PhOllamaModelNode &n, bool v) { n.setThinking(v); })
      .meta(PhMeta::Description,
            "Whether a thinking model (Qwen3, DeepSeek-R1) thinks before it "
            "answers: better answers, much slower.")
      .property(
          "contextLength",
          [](const PhOllamaModelNode &n) { return n.contextLength(); },
          [](PhOllamaModelNode &n, int v) { n.setContextLength(v); })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Tokens the model holds at once; 0 is the settings'. Past it the "
            "start of the conversation is cut without a word.")
      .property(
          "keepAliveMinutes",
          [](const PhOllamaModelNode &n) { return n.keepAliveMinutes(); },
          [](PhOllamaModelNode &n, int v) { n.setKeepAliveMinutes(v); })
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Description,
            "Minutes the model stays loaded after a request (-1: for ever, 0: "
            "the settings'). Loading it again takes seconds.");

  PhType<PhOllamaEmbeddingNode>("OllamaEmbeddingNode")
      .module("Ollama")
      .constructor<>()
      .base_class<PhProviderEmbedderNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Ollama Embedding"))
      .type_meta(PhMeta::Description,
                 "Ollama's embeddings (its embedding model in settings): wire "
                 "`embedder` to an Embed or Retrieve node.");
}
