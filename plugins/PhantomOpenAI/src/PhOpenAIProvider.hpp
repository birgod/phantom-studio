#pragma once

#include <PhAiProvider.hpp>
#include <memory>
#include <string>
#include <vector>

// OpenAI API provider: the Responses API, embeddings, transcription and
// speech, over HTTPS (no SDK). Settings take precedence over OPENAI_API_KEY;
// the address is a setting too, so a server with the same API (a local text
// to speech server) can stand in.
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
  bool supportsSpeech() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames() const override;
  std::vector<std::string> transcriptionModelNames() const override;
  std::vector<std::string> speechModelNames() const override;
  std::vector<PhAiVoice> speechVoices(const std::string &model) const override;
  PhAiSpeechControls speechControls() const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  std::vector<float> embed(const std::string &text) override;
  PhAiResponse transcribe(const PhAiTranscriptionRequest &request) override;
  // /v1/audio/speech, streamed: the first of a sentence is heard while the
  // rest is still being made.
  PhAiResponse synthesize(const PhAiSpeechRequest &request,
                          const SpeechCallback &onAudio) override;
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
