#pragma once

#include <PhAiProvider.hpp>
#include <memory>
#include <string>
#include <vector>

// whisper.cpp as a provider that only listens: speech to text on this
// machine, from a ggml model file. It does not converse, so no session, LLM
// node or agent ever falls back to it.
class PhWhisperProvider : public PhAiProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWhisperProvider();
  ~PhWhisperProvider() override;

  std::string name() const override { return "whisper"; }
  std::string displayName() const override { return "Whisper (local)"; }
  bool supportsChat() const override { return false; }
  bool supportsTranscription() const override { return true; }
  // Silero, when there is a model for it.
  bool supportsVoiceActivity() const override;
  bool modelsAreLocal() const override { return true; }
  // The setting's model (or the environment's) first, then the project's
  // Whisper model assets of that kind.
  std::vector<std::string> transcriptionModelNames() const override;
  std::vector<std::string> voiceModelNames() const override;
  std::unique_ptr<PhVoiceDetector>
  createVoiceDetector(const std::string &model) const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  PhAiResponse transcribe(const PhAiTranscriptionRequest &request) override;
};
