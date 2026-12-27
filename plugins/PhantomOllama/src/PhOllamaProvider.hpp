#pragma once

#include <ai/PhAiProvider.hpp>
#include "PhOllamaProtocol.hpp"

#include <string>
#include <vector>

// Ollama through its own API. It needs no key; a model it does not have, or a
// picture for one that does not see, it refuses and says so.
class PhOllamaProvider : public PhAiProvider {
public:
  std::string name() const override { return "ollama"; }
  std::string displayName() const override { return "Ollama"; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsStreaming() const override { return true; }
  bool supportsSchema() const override { return true; }
  bool supportsEmbedding() const override { return true; }
  // Only the setting's: read where nothing may wait (a model node's list),
  // and asking Ollama can take seconds. chat() takes the first model there
  // is when it is empty.
  std::string defaultModel() const override;
  // The models pulled into it (/api/tags).
  std::vector<std::string> modelNames(std::stop_token stop = {}) const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  PhAiResponse complete(const PhAiRequest &request,
                        const TokenCallback &onToken) override;
  std::vector<float> embed(const std::string &text) override;

  // As the settings say, where `options` leaves them at zero.
  PhAiResponse chat(const PhAiRequest &request,
                    PhOllamaProtocol::Options options,
                    const TokenCallback &onToken = {}) const;
  // The settings' options: what complete() asks with.
  static PhOllamaProtocol::Options settingsOptions();
};
