#pragma once

#include <ml/PhMlBackend.hpp>

// LibTorch backend (name "torch"), registered with PhProviderServer. Loads
// TorchScript models (.pt / .torchscript) into resident PhTorchSession
// instances. The CPU is always there; Cuda needs a CUDA or ROCm libtorch
// (PH_TORCH_DEVICE) and a GPU it can use, Metal the macOS build's MPS. Training
// (autograd) is a future addition on top of this inference path.
class PhTorchBackend : public PhMlBackend {
public:
  std::string name() const override { return "torch"; }
  std::string displayName() const override { return "LibTorch"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".pt", ".torchscript"};
  }
  bool supportsDevice(PhMlDevice device) const override;
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &desc) override;
};
