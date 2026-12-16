#include "ai/PhChatModel.hpp"

#include "ai/PhApiAgent.hpp"
#include "ai/PhMcpServer.hpp"

std::unique_ptr<PhAgentBackend>
PhChatModel::createAgent(const PhAgentEnvironment &environment) {
  if (!environment.mcp)
    return nullptr;
  auto agent = std::make_unique<PhApiAgent>(environment.mcp->catalog());
  agent->setMaxIterations(environment.maxIterations);
  agent->setKeptImages(environment.keptImages);
  return agent;
}

namespace {
class ProviderChatModel : public PhChatModel {
private:
  std::shared_ptr<PhAiProvider> _provider;
  PhChatSettings _settings;

public:
  ProviderChatModel(std::shared_ptr<PhAiProvider> provider,
                    PhChatSettings settings)
      : _provider(std::move(provider)), _settings(std::move(settings)) {
    if (_settings.model.empty())
      _settings.model = _provider->defaultModel();
  }

  std::string name() const override { return _provider->name(); }
  std::string displayName() const override { return _provider->displayName(); }
  std::string model() const override { return _settings.model; }
  bool supportsTools() const override { return _provider->supportsTools(); }
  bool supportsVision() const override { return _provider->supportsVision(); }
  bool supportsDocuments() const override {
    return _provider->supportsDocuments();
  }
  bool supportsStreaming() const override {
    return _provider->supportsStreaming();
  }
  bool supportsSchema() const override { return _provider->supportsSchema(); }

  PhAiResponse complete(const PhAiRequest &request,
                        const PhAiProvider::TokenCallback &onToken) override {
    PhAiRequest asked = request;
    asked.model = _settings.model;
    asked.temperature = _settings.temperature;
    asked.maxTokens = _settings.maxTokens;
    return onToken ? _provider->complete(asked, onToken)
                   : _provider->complete(asked);
  }

  std::unique_ptr<PhAgentBackend>
  createAgent(const PhAgentEnvironment &environment) override {
    if (auto own = _provider->createAgent(environment))
      return own;
    return PhChatModel::createAgent(environment);
  }
};
} // namespace

std::shared_ptr<PhChatModel> phChatModel(std::shared_ptr<PhAiProvider> provider,
                                         PhChatSettings settings) {
  if (!provider)
    return nullptr;
  return std::make_shared<ProviderChatModel>(std::move(provider),
                                             std::move(settings));
}
