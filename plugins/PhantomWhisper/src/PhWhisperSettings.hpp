#pragma once

#include <PhSettings.hpp>
#include <string>

// Where the Whisper models live on this machine, and how much of it to use.
// Personal to the machine, as a GGUF for Llama is: models are large and live
// wherever the person keeps them.
class PhWhisperSettings : public PhSettings {
public:
  std::string modelPath;
  // Silero, for telling speech from the rest (Voice Activity nodes). Empty
  // finds a ggml-silero-*.bin beside the model.
  std::string vadModelPath;
  int threads = 0; // 0 = as many as help
};
