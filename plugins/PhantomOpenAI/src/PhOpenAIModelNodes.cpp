#include "PhOpenAIModelNodes.hpp"

#include <reflection/PhReflection.hpp>

PhOpenAIModelNode::PhOpenAIModelNode() : PhProviderChatModelNode("openai") {
  setName("OpenAI Model");
}

PhCodexModelNode::PhCodexModelNode() : PhProviderChatModelNode("codex") {
  setName("Codex");
}

PhOpenAIEmbeddingNode::PhOpenAIEmbeddingNode()
    : PhProviderEmbedderNode("openai") {
  setName("OpenAI Embedding");
}

PH_REGISTRATION {
  PhType<PhOpenAIModelNode> openai("OpenAIModelNode");
  openai.module("OpenAI")
      .constructor<>()
      .base_class<PhProviderChatModelNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("OpenAI Model"))
      .type_meta(PhMeta::Description,
                 "The OpenAI API: wire `model` to an LLM, Vision or Agent "
                 "node.");
  phRegisterChatModelName(openai);
  phRegisterChatSampling(openai);

  PhType<PhCodexModelNode> codex("CodexModelNode");
  codex.module("OpenAI")
      .constructor<>()
      .base_class<PhProviderChatModelNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Codex"))
      .type_meta(PhMeta::Description,
                 "Codex, the CLI, with its own login and tools: wire `model` "
                 "to an Agent or LLM node.");
  phRegisterChatModelName(codex);

  PhType<PhOpenAIEmbeddingNode>("OpenAIEmbeddingNode")
      .module("OpenAI")
      .constructor<>()
      .base_class<PhProviderEmbedderNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("OpenAI Embedding"))
      .type_meta(PhMeta::Description,
                 "The OpenAI API's embeddings: wire `embedder` to an Embed or "
                 "Retrieve node.");
}
