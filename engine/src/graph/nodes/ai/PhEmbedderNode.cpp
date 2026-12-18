#include "graph/nodes/ai/PhEmbedderNode.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiServer.hpp"
#include "reflection/PhReflection.hpp"

PhEmbedderNode::PhEmbedderNode() {
  setName("Embedder");
  // Nothing to run: it is read when something is embedded.
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addOutput("embedder", "embedder");
}

PhEmbedderNode *phWiredEmbedder(const PhGraphNode &node,
                                const std::string &input) {
  return dynamic_cast<PhEmbedderNode *>(node.wiredInto(input));
}

std::shared_ptr<PhEmbedder> phTakeEmbedder(const PhGraphNode &node,
                                           std::string &error) {
  error.clear();
  if (const PhEmbedderNode *wired = phWiredEmbedder(node))
    return wired->embedder(error);
  error = "no embedder: wire an embedding node (OpenAI, Gemini, Llama) into "
          "`embedder`";
  return nullptr;
}

PhProviderEmbedderNode::PhProviderEmbedderNode(std::string provider)
    : _provider(std::move(provider)) {}

std::shared_ptr<PhEmbedder>
PhProviderEmbedderNode::embedder(std::string &error) const {
  auto *server = PhEngine::instance().findSubsystem<PhAiServer>();
  auto embedder =
      phEmbedder(server ? server->findProvider(_provider) : nullptr);
  if (!embedder)
    error = name() + ": " + _provider + " does not embed here";
  return embedder;
}

PH_REGISTRATION {
  PhType<PhEmbedderNode>("EmbedderNode")
      .module("Graph")
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "What embeds text, for an Embed or Retrieve node's "
                 "`embedder`.");
  PhType<PhProviderEmbedderNode>("ProviderEmbedderNode")
      .module("Graph")
      .base_class<PhEmbedderNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "A registered AI provider's embeddings, for an Embed or "
                 "Retrieve node's `embedder`.");
}
