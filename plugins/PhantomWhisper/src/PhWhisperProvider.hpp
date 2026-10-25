#pragma once

#include <PhAiProvider.hpp>
#include <memory>
#include <span>
#include <string>
#include <vector>

// What to transcribe a recording with: a Whisper model (an asset's id or a
// path; empty = the default), and hints -- the language (ISO-639-1, empty =
// let it tell) and words to expect.
struct PhWhisperTranscription {
  std::string model;
  std::string language;
  std::string prompt;
};

// whisper.cpp on this machine, from ggml model files: Silero as the voice
// detector a Voice Activity node names, and Whisper transcribing for the
// Whisper Transcriber node. It does not converse, so no session, LLM node or
// agent ever falls back to it. One for the process (the loaded model is
// shared); the plugin lets it go before it is unloaded.
class PhWhisperProvider : public PhAiProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWhisperProvider();
  ~PhWhisperProvider() override;

  static std::shared_ptr<PhWhisperProvider> shared();
  static void release();

  std::string name() const override { return "whisper"; }
  std::string displayName() const override { return "Whisper (local)"; }
  bool supportsChat() const override { return false; }
  // Silero, when there is a model for it.
  bool supportsVoiceActivity() const override;
  bool modelsAreLocal() const override { return true; }
  // The setting's model (or the environment's) first, then the project's
  // Whisper model assets of that kind.
  std::vector<std::string> transcriptionModels() const;
  std::vector<std::string> voiceModelNames() const override;
  std::unique_ptr<PhVoiceDetector>
  createVoiceDetector(const std::string &model) const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  // One at a time: a context cannot be called in parallel.
  PhAiResponse transcribe(std::span<const float> samples, int sampleRate,
                          const PhWhisperTranscription &transcription);
};
