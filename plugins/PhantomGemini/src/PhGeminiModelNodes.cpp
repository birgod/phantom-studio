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
      .base_class<PhProviderChatModelNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Gemini Model"))
      .type_meta(PhMeta::Description,
                 "The Gemini API: wire `model` to an LLM, Vision or Agent "
                 "node.");
  phRegisterChatModelName(gemini);
  phRegisterChatSampling(gemini);

  PhType<PhAntigravityModelNode> antigravity("AntigravityModelNode");
  antigravity.module("Gemini")
      .constructor<>()
      .base_class<PhProviderChatModelNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Antigravity"))
      .type_meta(PhMeta::Description,
                 "Antigravity, the CLI, with its own login and tools: wire "
                 "`model` to an Agent or LLM node.");
  phRegisterChatModelName(antigravity);

  PhType<PhGeminiEmbeddingNode>("GeminiEmbeddingNode")
      .module("Gemini")
      .constructor<>()
      .base_class<PhProviderEmbedderNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Gemini Embedding"))
      .type_meta(PhMeta::Description,
                 "The Gemini API's embeddings: wire `embedder` to an Embed or "
                 "Retrieve node.");
}
