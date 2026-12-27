#pragma once

#include <ai/PhAiProvider.hpp>

#include <memory>
#include <string>
#include <vector>

// OpenAI API provider: the Responses API and embeddings, over HTTPS (no SDK).
// Settings take precedence over OPENAI_API_KEY; the address is a setting too,
// so a server with the same API can stand in, asked by Chat Completions. Speech
// is the OpenAI Voice and OpenAI Transcriber nodes' (PhOpenAISpeechNodes).
class PhOpenAIProvider : public PhAiProvider {
public:
  std::string name() const override { return "openai"; }
  std::string displayName() const override { return "OpenAI API"; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsDocuments() const override { return true; }
  bool supportsStreaming() const override { return false; }
  bool supportsSchema() const override { return true; }
  bool supportsEmbedding() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames(std::stop_token stop = {}) const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  std::vector<float> embed(const std::string &text) override;
};

// Codex, the CLI. An agent of its own (PhCodexAgent); complete() is one turn
// of it.
class PhCodexProvider : public PhAiProvider {
public:
  std::string name() const override { return "codex"; }
  std::string displayName() const override { return "Codex"; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsStreaming() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames(std::stop_token stop = {}) const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  PhAiResponse complete(const PhAiRequest &request,
                        const TokenCallback &onToken) override;
  std::unique_ptr<PhAgentBackend>
  createAgent(const PhAgentEnvironment &environment) override;
};
