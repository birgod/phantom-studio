#pragma once

#include <PhAiProvider.hpp>
#include <string>
#include <vector>

// OpenAI Responses API provider. Talks to https://api.openai.com/v1/responses
// over HTTPS (no SDK). Settings take precedence over OPENAI_API_KEY.
class PhOpenAIProvider : public PhAiProvider {
public:
  std::string name() const override { return "openai"; }
  std::string displayName() const override { return "OpenAI API"; }
  Kind kind() const override { return Kind::Api; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsDocuments() const override { return true; }
  bool supportsStreaming() const override { return false; }
  bool supportsEmbedding() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames() const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  std::vector<float> embed(const std::string &text) override;
};

// Single-shot Codex CLI provider. Agent UI / graph code use PhCliAgent for
// tool-aware Codex turns; this provider lets generic provider lists expose
// Codex as a CLI backend.
class PhCodexProvider : public PhAiProvider {
public:
  std::string name() const override { return "codex"; }
  std::string displayName() const override { return "Codex"; }
  Kind kind() const override { return Kind::CliAgent; }
  bool supportsTools() const override { return true; }
  bool supportsStreaming() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames() const override;

  PhCliAgentConfig cliConfig() const override;
  PhAiResponse complete(const PhAiRequest &request) override;
};
