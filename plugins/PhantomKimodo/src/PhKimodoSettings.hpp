#pragma once

#include <settings/PhSettings.hpp>
#include "PhKimodoDownload.hpp"

#include <string>

// Where Kimodo's weights are on this machine and where they run. User scope:
// the weights are gigabytes kept wherever the person keeps them, not the
// project's. Runtime domain: a headless graph generates too.
class PhKimodoSettings : public PhSettings {
public:
  enum class Device { Auto, Cpu, Vulkan };

  // A converted motion checkpoint (kimodo-soma-rp-v1.1-f32.gguf, ...).
  std::string motionModel;
  // The text encoder bundle (Llama-3-Kimodo-Q8_0.gguf, tokenizer.gguf
  // beside it).
  std::string textEncoder;
  Device device = Device::Auto;
  int cpuThreads = 0; // 0 = PhThread::backgroundComputeThreads()
  int diffusionSteps = 20;

  // Download Models: where the weights go (empty: cache://kimodo/models),
  // and which text encoder.
  std::string modelDirectory;
  PhKimodoTextQuantization textQuantization = PhKimodoTextQuantization::Q8_0;
};

// Where Download Models puts the weights.
std::string phKimodoModelDirectory();
