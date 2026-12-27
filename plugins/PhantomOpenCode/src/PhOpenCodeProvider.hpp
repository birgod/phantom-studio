#pragma once

#include <ai/PhAiProvider.hpp>

#include <memory>
#include <string>
#include <vector>

// OpenCode, the CLI, on whichever model it is set to. An agent of its own
// (PhOpenCodeAgent); complete() is one turn of it without tools.
class PhOpenCodeProvider : public PhAiProvider {
public:
  std::string name() const override { return "opencode"; }
  std::string displayName() const override { return "OpenCode"; }
  bool supportsTools() const override { return true; }
  // The model's to do: OpenCode tells one that cannot what it was not shown.
  bool supportsVision() const override { return true; }
  bool supportsDocuments() const override { return true; }
  bool supportsStreaming() const override { return true; }
  // Empty: the model its user chose.
  std::string defaultModel() const override { return {}; }
  std::vector<std::string> modelNames(std::stop_token stop = {}) const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  PhAiResponse complete(const PhAiRequest &request,
                        const TokenCallback &onToken) override;
  std::unique_ptr<PhAgentBackend>
  createAgent(const PhAgentEnvironment &environment) override;

  // A line of `opencode models` as a model's name; empty for any other.
  static std::string modelName(const std::string &line);
};
