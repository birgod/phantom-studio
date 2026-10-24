#pragma once

#include <PhAiProvider.hpp>
#include <memory>
#include <string>
#include <vector>

// OpenAI Responses API provider. Talks to https://api.openai.com/v1/responses
// over HTTPS (no SDK). Settings take precedence over OPENAI_API_KEY.
class PhOpenAIProvider : public PhAiProvider {
public:
  std::string name() const override { return "openai"; }
  std::string displayName() const override { return "OpenAI API"; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsDocuments() const override { return true; }
  bool supportsStreaming() const override { return false; }
  bool supportsEmbedding() const override { return true; }
  bool supportsTranscription() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames() const override;
  std::vector<std::string> transcriptionModelNames() const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  std::vector<float> embed(const std::string &text) override;
  PhAiResponse transcribe(const PhAiTranscriptionRequest &request) override;
};

// Codex, the CLI. An agent of its own (PhCodexAgent); complete() is one turn
// of it.
class PhCodexProvider : public PhAiProvider {
public:
  std::string name() const override { return "codex"; }
  std::string displayName() const override { return "Codex"; }
  bool supportsTools() const override { return true; }
  bool supportsStreaming() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames() const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  std::unique_ptr<PhAgentBackend>
  createAgent(const PhAgentEnvironment &environment) override;
};
