#include "ai/PhEmbedder.hpp"

#include "ai/PhAiProvider.hpp"
#include "ai/PhAiServer.hpp"

namespace {
class ProviderEmbedder : public PhEmbedder {
private:
  std::shared_ptr<PhAiProvider> _provider;

public:
  explicit ProviderEmbedder(std::shared_ptr<PhAiProvider> provider)
      : _provider(std::move(provider)) {}

  std::string name() const override { return _provider->name(); }
  std::string displayName() const override { return _provider->displayName(); }
  std::vector<float> embed(const std::string &text) override {
    return _provider->embed(text);
  }
};
} // namespace

std::shared_ptr<PhEmbedder> phEmbedder(std::shared_ptr<PhAiProvider> provider) {
  if (!provider || !provider->supportsEmbedding())
    return nullptr;
  return std::make_shared<ProviderEmbedder>(std::move(provider));
}

std::shared_ptr<PhEmbedder> phResolveEmbedder(const PhAiServer &server,
                                              const std::string &name) {
  return phEmbedder(server.resolveProvider(name, PhAiNeed::Embedding));
}
