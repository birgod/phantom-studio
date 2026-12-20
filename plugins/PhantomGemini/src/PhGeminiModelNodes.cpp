#include "PhGeminiModelNodes.hpp"

#include <reflection/PhReflection.hpp>

PhGeminiModelNode::PhGeminiModelNode() : PhProviderChatModelNode("gemini") {
  setName("Gemini Model");
}

PhAntigravityModelNode::PhAntigravityModelNode()
    : PhProviderChatModelNode("antigravity") {
  setName("Antigravity");
}

PhGeminiEmbeddingNode::PhGeminiEmbeddingNode()
    : PhProviderEmbedderNode("gemini") {
  setName("Gemini Embedding");
}

PH_REGISTRATION {
  PhType<PhGeminiModelNode> gemini("GeminiModelNode");
  gemini.module("Gemini")
      .constructor<>()
      .base<PhProviderChatModelNode>()
      .typeMeta(PhMeta::Category, "AI")
      .typeMeta(PhMeta::Label, "Gemini Model")
      .typeMeta(PhMeta::Description,
                "The Gemini API: wire `model` to an LLM, Vision or Agent "
                "node.");
  phRegisterChatModelName(gemini);
  phRegisterChatSampling(gemini);

  PhType<PhAntigravityModelNode> antigravity("AntigravityModelNode");
  antigravity.module("Gemini")
      .constructor<>()
      .base<PhProviderChatModelNode>()
      .typeMeta(PhMeta::Category, "AI")
      .typeMeta(PhMeta::Label, "Antigravity")
      .typeMeta(PhMeta::Description,
                "Antigravity, the CLI, with its own login and tools: wire "
                "`model` to an Agent or LLM node.");
  phRegisterChatModelName(antigravity);

  PhType<PhGeminiEmbeddingNode>("GeminiEmbeddingNode")
      .module("Gemini")
      .constructor<>()
      .base<PhProviderEmbedderNode>()
      .typeMeta(PhMeta::Category, "AI")
      .typeMeta(PhMeta::Label, "Gemini Embedding")
      .typeMeta(PhMeta::Description,
                "The Gemini API's embeddings: wire `embedder` to an Embed or "
                "Retrieve node.");
}
