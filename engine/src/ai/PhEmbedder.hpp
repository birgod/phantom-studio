#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

class PhAiProvider;
class PhAiServer;

// What turns text into a vector for retrieval: what an Embed or Retrieve node
// runs -- wired in from a plugin's embedding node -- and what a knowledge base
// embeds with. Blocking; callers run it off their thread.
class PH_API PhEmbedder {
public:
  virtual ~PhEmbedder() = default;

  // Vectors from embedders of different names do not compare: what is embedded
  // again when the embedder changes.
  virtual std::string name() const = 0;
  virtual std::string displayName() const = 0;
  // Empty when it could not.
  virtual std::vector<float> embed(const std::string &text) = 0;
};

// A provider's embeddings. Null without one, or when it does not embed.
PH_API std::shared_ptr<PhEmbedder>
phEmbedder(std::shared_ptr<PhAiProvider> provider);

// The provider a knowledge base names (empty = the default that embeds), as an
// embedder. Null when there is none that embeds.
PH_API std::shared_ptr<PhEmbedder> phResolveEmbedder(const PhAiServer &server,
                                                     const std::string &name);
