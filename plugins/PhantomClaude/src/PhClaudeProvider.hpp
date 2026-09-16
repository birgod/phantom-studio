#pragma once

#include <PhAiProvider.hpp>
#include <string>
#include <vector>

// Anthropic Claude API provider. Talks to https://api.anthropic.com/v1/messages
// over HTTPS (no SDK). The API key comes from PhClaudeSettings, falling back to
// the ANTHROPIC_API_KEY env var (which is what CI has).
class PhClaudeProvider : public PhAiProvider {
public:
  std::string name() const override { return "claude"; }
  std::string displayName() const override { return "Claude API"; }
  Kind kind() const override { return Kind::Api; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsDocuments() const override { return true; } // PDF
  bool supportsStreaming() const override { return false; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames() const override;

  PhAiResponse complete(const PhAiRequest &request) override;
};

class PhClaudeCodeProvider : public PhAiProvider {
public:
  std::string name() const override { return "claude-code"; }
  std::string displayName() const override { return "Claude Code"; }
  Kind kind() const override { return Kind::CliAgent; }
  bool supportsTools() const override { return true; }
  bool supportsStreaming() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames() const override;

  PhCliAgentConfig cliConfig() const override;
  PhAiResponse complete(const PhAiRequest &request) override;
};
