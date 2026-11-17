#pragma once

#include <ml/PhMlBackend.hpp>

// ONNX Runtime backend (name "onnx"), registered with PhProviderServer. Loads
// .onnx models into resident PhOnnxSession instances. The CPU always; Cuda with
// a GPU build (PH_ONNXRUNTIME_DEVICE) and CUDA + cuDNN installed, Metal through
// CoreML on macOS.
class PhOnnxBackend : public PhMlBackend {
public:
  std::string name() const override { return "onnx"; }
  std::string displayName() const override { return "ONNX Runtime"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".onnx"};
  }
  bool supportsDevice(PhMlDevice device) const override;
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &desc) override;
};
