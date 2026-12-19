#include "PhLlamaModelNodes.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiOptions.hpp>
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
  setModel(_asset ? _asset->id() : std::string());
  notifyPropertyChanged("modelAsset");
}

std::string PhLlamaModelNode::modelAssetOptions() const {
  auto *server = PhEngine::instance().findSubsystem<PhAiServer>();
  auto provider = server ? server->findProvider(this->provider()) : nullptr;
  if (!provider)
    return "\tDefault";
  const std::string fallback = provider->defaultModel();
  std::string choices = "\tDefault";
  if (!fallback.empty())
    choices += " (" + phAiModelLabel(fallback) + ")";
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  for (const auto &model : provider->modelNames())
    if (assets && assets->findById(model))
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
      .method("modelAssetOptions", &PhLlamaModelNode::modelAssetOptions)
      .meta(PhMeta::ReadOnly, true)
      .property("modelAsset", &PhLlamaModelNode::modelAsset,
                &PhLlamaModelNode::setModelAsset)
      .meta(PhMeta::NoLease, true)
      .meta(PhMeta::OptionsMethod, "modelAssetOptions")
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
