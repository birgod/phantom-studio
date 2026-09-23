#pragma once

#include <PhAiProvider.hpp>
#include <string>
#include <vector>

// Gemini Interactions API provider. Talks to
// https://generativelanguage.googleapis.com/v1beta/interactions over HTTPS
// (no SDK). Credentials come from settings or the environment.
class PhGeminiProvider : public PhAiProvider {
public:
  std::string name() const override { return "gemini"; }
  std::string displayName() const override { return "Gemini API"; }
  Kind kind() const override { return Kind::Api; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsStreaming() const override { return false; }
  bool supportsEmbedding() const override { return true; }
  bool supportsDocuments() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames() const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  std::vector<float> embed(const std::string &text) override;
};

// Single-shot Antigravity CLI provider. Agent UI / graph code use PhCliAgent;
// this provider exposes the backend through PhAiServer.
class PhAntigravityProvider : public PhAiProvider {
public:
  std::string name() const override { return "antigravity"; }
  std::string displayName() const override { return "Antigravity CLI"; }
  Kind kind() const override { return Kind::CliAgent; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return false; }
  bool supportsStreaming() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames() const override;

  PhCliAgentConfig cliConfig() const override;
  PhAiResponse complete(const PhAiRequest &request) override;
  PhAiResponse complete(const PhAiRequest &request,
                        const TokenCallback &onToken) override;
};
