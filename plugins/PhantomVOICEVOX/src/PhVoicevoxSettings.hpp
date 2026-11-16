#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// Where VOICEVOX is on this machine: the engine an app runs, and how the core
// runs. User scope: both are this machine's facts, not the project's (the
// voice models are its assets).
// Runtime domain: a headless graph speaks too.
class PhVoicevoxSettings : public PhSettings {
public:
  enum class Acceleration { Auto, Cpu, Gpu };

  // Any engine that speaks the VOICEVOX API: AivisSpeech is :10101.
  std::string engineUrl = "http://127.0.0.1:50021";

  // Another VOICEVOX ONNX Runtime than the bundle's CPU build (the
  // downloader's CUDA or DirectML one): the downloader's folder
  // (voicevox_core/), a folder with the library, or the library itself.
  std::string onnxruntime;
  Acceleration acceleration = Acceleration::Auto;
  int cpuThreads = 0; // 0 = PhThread::backgroundComputeThreads()
};
