#pragma once

#include <scene/graph/nodes/ai/PhChatModelNode.hpp>
#include <scene/graph/nodes/ai/PhEmbedderNode.hpp>
#include "PhOllamaProtocol.hpp"

// A model Ollama runs, for an LLM, Vision or Agent node. Besides the model and
// its sampling it says what only Ollama is told: whether the model thinks,
// how much it holds, and how long it stays loaded (zero: the settings').
class PhOllamaModelNode : public PhProviderChatModelNode {
private:
  PhOllamaProtocol::Options _options;

public:
  PhOllamaModelNode();

  bool thinking() const { return _options.thinking; }
  void setThinking(bool thinking);
  int contextLength() const { return _options.contextLength; }
  void setContextLength(int tokens);
  int keepAliveMinutes() const { return _options.keepAliveMinutes; }
  void setKeepAliveMinutes(int minutes);

  std::shared_ptr<PhChatModel> chatModel(std::string &error) const override;
};

// Ollama's embeddings, for an Embed or Retrieve node.
class PhOllamaEmbeddingNode : public PhProviderEmbedderNode {
public:
  PhOllamaEmbeddingNode();
};
