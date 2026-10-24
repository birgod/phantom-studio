#include "PhAiEmbedding.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"

namespace PhAiEmbedding {

PhAiProvider *resolveEmbeddingProvider(PhAiServer &server,
                                       const std::string &name) {
  if (!name.empty()) {
    PhAiProvider *provider = server.getProvider(name);
    return (provider && provider->supportsEmbedding()) ? provider : nullptr;
  }

  return server.getDefaultProvider(PhAiNeed::Embedding);
}

} // namespace PhAiEmbedding
