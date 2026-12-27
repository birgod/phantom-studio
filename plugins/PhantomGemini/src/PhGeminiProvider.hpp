#pragma once

#include <ai/PhAiProvider.hpp>

#include <memory>
#include <string>
#include <vector>

// Gemini Interactions API provider. Talks to
// https://generativelanguage.googleapis.com/v1beta/interactions over HTTPS
// (no SDK). Credentials come from settings or the environment. Speech is the
// Gemini Voice and Gemini Transcriber nodes' (PhGeminiSpeechNodes).
class PhGeminiProvider : public PhAiProvider {
public:
  std::string name() const override { return "gemini"; }
  std::string displayName() const override { return "Gemini API"; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsStreaming() const override { return false; }
  bool supportsEmbedding() const override { return true; }
  bool supportsDocuments() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames(std::stop_token stop = {}) const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  std::vector<float> embed(const std::string &text) override;
};

// The Antigravity CLI. An agent of its own (PhAntigravityAgent); complete()
// is one turn of it.
class PhAntigravityProvider : public PhAiProvider {
public:
  std::string name() const override { return "antigravity"; }
  std::string displayName() const override { return "Antigravity CLI"; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return false; }
  bool supportsStreaming() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames(std::stop_token stop = {}) const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  PhAiResponse complete(const PhAiRequest &request,
                        const TokenCallback &onToken) override;
  std::unique_ptr<PhAgentBackend>
  createAgent(const PhAgentEnvironment &environment) override;
};
