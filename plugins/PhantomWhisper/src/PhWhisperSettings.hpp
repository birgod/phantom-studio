#pragma once

#include <PhSettings.hpp>
#include <string>

// Where the Whisper models live on this machine, and how much of it to use.
// Personal to the machine, as a GGUF for Llama is: models are large and live
// wherever the person keeps them.
class PhWhisperSettings : public PhSettings {
public:
  std::string modelPath;
  int threads = 0; // 0 = as many as help
};
