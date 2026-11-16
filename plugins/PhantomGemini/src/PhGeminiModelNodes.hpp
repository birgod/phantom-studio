#pragma once

#include <scene/graph/nodes/ai/PhChatModelNode.hpp>
#include <scene/graph/nodes/ai/PhEmbedderNode.hpp>

// The Gemini API's models, for an LLM, Vision or Agent node.
class PhGeminiModelNode : public PhProviderChatModelNode {
public:
  PhGeminiModelNode();
};

// Antigravity, the CLI: an agent of its own.
class PhAntigravityModelNode : public PhProviderChatModelNode {
public:
  PhAntigravityModelNode();
};

// The Gemini API's embeddings, for an Embed or Retrieve node.
class PhGeminiEmbeddingNode : public PhProviderEmbedderNode {
public:
  PhGeminiEmbeddingNode();
};
