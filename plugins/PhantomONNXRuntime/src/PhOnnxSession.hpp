#pragma once

#include <ml/PhMlBackend.hpp>

#include <memory>

// A resident ONNX Runtime model. Wraps an Ort::Session, introspects its input /
// output specs, and runs inference converting PhTensor <-> Ort::Value. All Ort
// types stay in the .cpp (pimpl) so the vendor header never leaks.
class PhOnnxSession : public PhMlSession {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhOnnxSession(const PhModelDesc &desc);

  // Whether this build has the device's execution provider (Cuda: a GPU
  // archive; Metal: CoreML on macOS). It may still not run there: the CUDA
  // provider needs CUDA and cuDNN installed, which only a session finds out.
  static bool deviceAvailable(PhMlDevice device);
  ~PhOnnxSession() override;

  bool isValid() const override;
  std::vector<PhTensorSpec> inputSpecs() const override;
  std::vector<PhTensorSpec> outputSpecs() const override;
  PhTensorMap run(const PhTensorMap &inputs) override;
  // The model's custom metadata (metadata_props), read once at load.
  std::map<std::string, std::string> metadata() const override;
};
