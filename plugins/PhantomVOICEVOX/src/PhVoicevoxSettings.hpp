#pragma once

#include <PhSettings.hpp>
#include <string>

// Where VOICEVOX is on this machine: the engine an app runs, and the files
// VOICEVOX's downloader fetched for the core. User scope: both are this
// machine's facts, not the project's. Runtime domain: a headless graph speaks
// too.
class PhVoicevoxSettings : public PhSettings {
public:
  enum class Acceleration { Auto, Cpu, Gpu };

  // Any engine that speaks the VOICEVOX API: AivisSpeech is :10101.
  std::string engineUrl = "http://127.0.0.1:50021";

  // The downloader's folder (voicevox_core/): its onnxruntime/lib holds the
  // runtime the core loads, its models/vvms the voices beside the project's.
  std::string directory;
  // The VOICEVOX ONNX Runtime library itself, when it is somewhere else.
  std::string onnxruntime;
  Acceleration acceleration = Acceleration::Auto;
  int cpuThreads = 0; // 0 = as many as suit the machine
};
