#pragma once

#include <PhAiProvider.hpp>
#include <string>

// OpenAI Responses API provider. Talks to https://api.openai.com/v1/responses
// over HTTPS (no SDK). The API key is read from OPENAI_API_KEY.
class PhOpenAIProvider : public PhAiProvider {
public:
  std::string name() const override { return "openai"; }
  std::string displayName() const override { return "OpenAI API"; }
  Kind kind() const override { return Kind::Api; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsStreaming() const override { return false; }

  PhAiResponse complete(const PhAiRequest &request) override;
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

  PhCliAgentConfig cliConfig() const override;
  PhAiResponse complete(const PhAiRequest &request) override;
};
