#pragma once

#include <scene/graph/nodes/ai/PhChatModelNode.hpp>
#include <scene/graph/nodes/ai/PhEmbedderNode.hpp>

// The OpenAI API's models (or a server with the same API, at the OpenAI
// settings' base URL), for an LLM, Vision or Agent node.
class PhOpenAIModelNode : public PhProviderChatModelNode {
public:
  PhOpenAIModelNode();
};

// Codex, the CLI: an agent of its own.
class PhCodexModelNode : public PhProviderChatModelNode {
public:
  PhCodexModelNode();
};

// The OpenAI API's embeddings, for an Embed or Retrieve node.
class PhOpenAIEmbeddingNode : public PhProviderEmbedderNode {
public:
  PhOpenAIEmbeddingNode();
};
