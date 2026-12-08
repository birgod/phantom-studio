#pragma once

#include <ai/PhAiTypes.hpp>

#include <memory>
#include <span>
#include <string>
#include <vector>

class PhVoiceDetector;

// What to transcribe a recording with: a Whisper model (an asset's id or a
// path; empty = the default), and hints -- the language (ISO-639-1, empty =
// let it tell) and words to expect.
struct PhWhisperTranscription {
  std::string model;
  std::string language;
  std::string prompt;
  // Listens only as far as the recording goes (whisper.cpp's audio_ctx, at
  // least about 5 s), not the 30 s window the model was trained on, and
  // decodes once, at most 16 tokens a second: a short phrase is heard several
  // times faster, a little less surely.
  bool fitContext = false;
};

// whisper.cpp on this machine, from ggml model files: Whisper transcribing for
// the Whisper Transcriber node, and Silero detecting speech for the Silero
// Detector node. No provider: it neither converses nor is chosen by name. One
// for the process (the loaded model is shared); the plugin lets it go before
// it is unloaded.
class PhWhisperRuntime {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWhisperRuntime();
  ~PhWhisperRuntime();

  static std::shared_ptr<PhWhisperRuntime> shared();
  static void release();

  // The setting's model (or the environment's) first, then the project's
  // Whisper model assets of that kind.
  std::vector<std::string> transcriptionModels() const;
  std::vector<std::string> voiceDetectorModels() const;

  // One at a time: a context cannot be called in parallel.
  PhAiResponse transcribe(std::span<const float> samples, int sampleRate,
                          const PhWhisperTranscription &transcription);
  // Silero on one stream, of `model` (an asset's id or a path; empty = the
  // default). Null with `error` saying why.
  std::unique_ptr<PhVoiceDetector>
  createVoiceDetector(const std::string &model, std::string &error) const;
};

// A node's model dropdown: Default (naming what it is) first, then the model
// assets among `models` -- the default may be a path (the settings'), which
// is not something to pick.
std::string phWhisperModelChoices(const std::vector<std::string> &models);
