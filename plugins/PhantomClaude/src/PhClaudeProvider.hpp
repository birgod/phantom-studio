#pragma once

#include <PhAiProvider.hpp>
#include <string>

// Anthropic Claude API provider. Talks to https://api.anthropic.com/v1/messages
// over HTTPS (no SDK). The API key is read from the ANTHROPIC_API_KEY env var.
class PhClaudeProvider : public PhAiProvider {
public:
  std::string name() const override { return "claude"; }
  Kind kind() const override { return Kind::Api; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsStreaming() const override { return false; }

  PhAiResponse complete(const PhAiRequest &request) override;
};
