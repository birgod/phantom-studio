#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// This machine's default Whisper models, and how much of it to use. A node
// that names a model asset of the project uses that; these are what Default
// means here -- a model that lives outside every project.
class PhWhisperSettings : public PhSettings {
public:
  std::string modelPath;
  // Silero, for telling speech from the rest (Silero Detector nodes).
  std::string vadModelPath;
  int threads = 0; // 0 = PhThread::backgroundComputeThreads()
};
