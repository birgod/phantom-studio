#pragma once

#include <PhAiProvider.hpp>
#include <memory>
#include <string>
#include <vector>

// Gemini Interactions API provider. Talks to
// https://generativelanguage.googleapis.com/v1beta/interactions over HTTPS
// (no SDK). Credentials come from settings or the environment.
class PhGeminiProvider : public PhAiProvider {
public:
  std::string name() const override { return "gemini"; }
  std::string displayName() const override { return "Gemini API"; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return true; }
  bool supportsStreaming() const override { return false; }
  bool supportsEmbedding() const override { return true; }
  bool supportsDocuments() const override { return true; }
  bool supportsTranscription() const override { return true; }
  std::string defaultModel() const override;
  std::vector<std::string> modelNames() const override;
  // Its multimodal models listen as well as they read.
  std::vector<std::string> transcriptionModelNames() const override {
    return modelNames();
  }

  bool supportsSpeech() const override { return true; }
  std::vector<std::string> speechModelNames() const override;
  std::vector<PhAiVoice> speechVoices(const std::string &model) const override;
  PhAiSpeechControls speechControls() const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  std::vector<float> embed(const std::string &text) override;
  PhAiResponse transcribe(const PhAiTranscriptionRequest &request) override;
  // A sentence a request, whole: how to say it goes in `instructions` (a
  // style: "cheerfully", "whispering", "slowly"), not in the text.
  PhAiResponse synthesize(const PhAiSpeechRequest &request,
                          const SpeechCallback &onAudio) override;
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
  std::vector<std::string> modelNames() const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  PhAiResponse complete(const PhAiRequest &request,
                        const TokenCallback &onToken) override;
  std::unique_ptr<PhAgentBackend>
  createAgent(const PhAgentEnvironment &environment) override;
};
