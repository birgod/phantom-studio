#pragma once

#include <ai/PhAiProvider.hpp>

#include <memory>
#include <string>
#include <vector>

// Anthropic Claude API provider. Talks to https://api.anthropic.com/v1/messages
// over HTTPS (no SDK). The API key comes from PhClaudeSettings, falling back to
// the ANTHROPIC_API_KEY env var (which is what CI has).
class PhClaudeProvider : public PhAiProvider {
public:
  std::string name() const override { return "claude"; }
  std::string displayName() const override { return "Claude API"; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsDocuments() const override { return true; } // PDF
  bool supportsStreaming() const override { return false; }
  bool supportsSchema() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames() const override;

  PhAiResponse complete(const PhAiRequest &request) override;
};

class PhClaudeCodeSignIn;

// Claude Code, the CLI. An agent of its own (PhClaudeCodeAgent) with its own
// login; complete() is one turn of it.
class PhClaudeCodeProvider : public PhAiProvider {
public:
  PhClaudeCodeProvider();
  ~PhClaudeCodeProvider() override; // ends a sign-in the editor is waiting on

  std::string name() const override { return "claude-code"; }
  std::string displayName() const override { return "Claude Code"; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; } // stream-json images
  bool supportsDocuments() const override { return true; }
  bool supportsStreaming() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames() const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  PhAiResponse complete(const PhAiRequest &request,
                        const TokenCallback &onToken) override;
  std::unique_ptr<PhAgentBackend>
  createAgent(const PhAgentEnvironment &environment) override;
  std::shared_ptr<PhAiSignIn> signIn() const override;

private:
  std::shared_ptr<PhClaudeCodeSignIn> _signIn;
};
