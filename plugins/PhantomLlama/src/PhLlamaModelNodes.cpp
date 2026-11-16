#include "PhLlamaModelNodes.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiChoices.hpp>
#include <ai/PhAiServer.hpp>
#include <asset/PhAssetServer.hpp>
#include <reflection/PhReflection.hpp>

PhLlamaModelNode::PhLlamaModelNode() : PhProviderChatModelNode("llama") {
  setName("Llama Model");
}

void PhLlamaModelNode::setModelAsset(PhRef<PhLlamaModelResource> asset) {
  if (_asset.shared() == asset.shared())
    return;
  _asset = asset;
  setModel(_asset ? _asset->getId() : std::string());
  notifyPropertyChanged("modelAsset");
}

std::string PhLlamaModelNode::modelAssetChoices() const {
  auto *server = PhEngine::getInstance().findSubsystem<PhAiServer>();
  auto provider = server ? server->getProvider(this->provider()) : nullptr;
  if (!provider)
    return "\tDefault";
  const std::string fallback = provider->defaultModel();
  std::string choices = "\tDefault";
  if (!fallback.empty())
    choices += " (" + phAiModelLabel(fallback) + ")";
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  for (const auto &model : provider->modelNames())
    if (assets && assets->getById(model))
      choices += "\n" + model + "\t" + phAiModelLabel(model);
  return choices;
}

PhLlamaEmbeddingNode::PhLlamaEmbeddingNode() : PhProviderEmbedderNode("llama") {
  setName("Llama Embedding");
}

PH_REGISTRATION {
  PhType<PhLlamaModelNode> llama("LlamaModelNode");
  llama.module("Llama")
      .constructor<>()
      .base_class<PhProviderChatModelNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Llama Model"))
      .type_meta(PhMeta::Description,
                 "A GGUF model run here (llama.cpp): wire `model` to an LLM "
                 "or Agent node.")
      .method("modelAssetChoices", &PhLlamaModelNode::modelAssetChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("modelAsset", &PhLlamaModelNode::modelAsset,
                &PhLlamaModelNode::setModelAsset)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "modelAssetChoices")
      .meta("label", std::string("model"))
      .meta(PhMeta::Description,
            "The model: a GGUF asset of the project, picked or dropped from "
            "the asset browser. Empty is the Llama settings' model, then the "
            "project's first.");
  phRegisterChatSampling(llama);

  PhType<PhLlamaEmbeddingNode>("LlamaEmbeddingNode")
      .module("Llama")
      .constructor<>()
      .base_class<PhProviderEmbedderNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Llama Embedding"))
      .type_meta(PhMeta::Description,
                 "llama.cpp's embeddings, of the model it has loaded: wire "
                 "`embedder` to an Embed or Retrieve node.");
}
