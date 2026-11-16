#pragma once

#include <resource/ai/PhAiModelResource.hpp>

#include <string>

// What a .bin is, read from its first bytes: its name says nothing (a copy
// can be renamed, and other tools ship .bin too).
enum class PhWhisperFileKind {
  Missing,
  Whisper,       // a ggml Whisper model: transcribes
  VoiceDetector, // a ggml Silero model: tells speech from the rest
  PyTorch,       // a Transformers checkpoint (pytorch_model.bin): not for us
  Unknown,       // anything else
};

// A ggml file's header names its model type where a Whisper model's has the
// size of its vocabulary; a PyTorch checkpoint is a zip.
PhWhisperFileKind phWhisperFileKind(const std::string &path);

// Why a file cannot be used as `wanted` (Whisper or VoiceDetector), or empty
// when it can: what to get instead, when it is the wrong download.
std::string phWhisperFileProblem(const std::string &path,
                                 PhWhisperFileKind wanted);

// A model file for whisper.cpp, imported into the project (or referenced
// where it lies). Both kinds whisper.cpp reads come as .bin: a Whisper model
// and a Silero one; the file says which.
class PhWhisperModelResource : public PhAiModelResource {
private:
  PhWhisperFileKind _kind = PhWhisperFileKind::Missing;

public:
  PhWhisperFileKind fileKind() const { return _kind; }
  bool isVoiceDetector() const {
    return _kind == PhWhisperFileKind::VoiceDetector;
  }
  std::string kind() const;

protected:
  void sourceChanged() override;
};
