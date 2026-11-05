#pragma once

#include "PhLlamaModelResource.hpp"
#include <PhChatModelNode.hpp>
#include <PhEmbedderNode.hpp>
#include <PhRef.hpp>

// A GGUF model run here (llama.cpp), for an LLM or Agent node: a model asset
// of the project.
class PhLlamaModelNode : public PhProviderChatModelNode {
private:
  PhRef<PhLlamaModelResource> _asset;

public:
  PhLlamaModelNode();

  // Empty is the default: the Llama settings' model, then the project's
  // first.
  PhRef<PhLlamaModelResource> modelAsset() const { return _asset; }
  void setModelAsset(PhRef<PhLlamaModelResource> asset);

  std::string modelAssetChoices() const;
};

// llama.cpp's embeddings, of the model it has loaded, for an Embed or Retrieve
// node.
class PhLlamaEmbeddingNode : public PhProviderEmbedderNode {
public:
  PhLlamaEmbeddingNode();
};
