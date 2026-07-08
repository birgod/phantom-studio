#pragma once

#include <PhMlBackend.hpp>

// LibTorch backend (name "torch"), registered with PhMlServer. Loads TorchScript
// models (.pt / .torchscript) into resident PhTorchSession instances. CPU only
// for now; a CUDA-enabled libtorch can be swapped in later. Training (autograd)
// is a future addition on top of this inference path.
class PhTorchBackend : public PhMlBackend {
public:
  std::string name() const override { return "torch"; }
  std::string displayName() const override { return "LibTorch"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".pt", ".torchscript"};
  }
  bool supportsDevice(PhMlDevice device) const override {
    return device == PhMlDevice::Auto || device == PhMlDevice::Cpu;
  }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &desc) override;
};
