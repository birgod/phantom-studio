#pragma once

#include "ai/PhEmbedder.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// What embeds text, wired into an Embed or Retrieve node's `embedder`. A
// plugin derives one per service and says what it can be told as the node's
// own properties.
class PH_API PhEmbedderNode : public PhGraphNode {
public:
  PhEmbedderNode();

  // The embedder as the properties are now; null with `error` saying why. On
  // the graph thread; what it returns is used off it.
  virtual std::shared_ptr<PhEmbedder> embedder(std::string &error) const = 0;
};

PH_API PhEmbedderNode *phWiredEmbedder(const PhGraphNode &node,
                                       const std::string &input = "embedder");
// The embedder wired into `node`'s `embedder`, as set up now; null with
// `error` saying why. On the graph thread.
PH_API std::shared_ptr<PhEmbedder> phTakeEmbedder(const PhGraphNode &node,
                                                  std::string &error);

// A registered provider's embeddings.
class PH_API PhProviderEmbedderNode : public PhEmbedderNode {
private:
  std::string _provider;

public:
  explicit PhProviderEmbedderNode(std::string provider);

  std::shared_ptr<PhEmbedder> embedder(std::string &error) const override;
};
