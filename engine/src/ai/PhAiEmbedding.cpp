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

  if (PhAiProvider *def = server.getDefaultProvider();
      def && def->supportsEmbedding())
    return def;

  for (const auto &providerName : server.getProviderNames()) {
    PhAiProvider *provider = server.getProvider(providerName);
    if (provider && provider->supportsEmbedding())
      return provider;
  }
  return nullptr;
}

} // namespace PhAiEmbedding
