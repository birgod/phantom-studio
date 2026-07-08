#pragma once

#include <PhMlBackend.hpp>

// ONNX Runtime backend (name "onnx"), registered with PhMlServer. Loads .onnx
// models into resident PhOnnxSession instances. CPU execution provider; CUDA
// can be enabled later (see conanfile with_cuda).
class PhOnnxBackend : public PhMlBackend {
public:
  std::string name() const override { return "onnx"; }
  std::string displayName() const override { return "ONNX Runtime"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".onnx"};
  }
  bool supportsDevice(PhMlDevice device) const override {
    return device == PhMlDevice::Auto || device == PhMlDevice::Cpu;
  }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &desc) override;
};
