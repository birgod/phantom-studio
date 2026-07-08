#pragma once

#include <PhMlBackend.hpp>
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
  ~PhOnnxSession() override;

  bool isValid() const override;
  std::vector<PhTensorSpec> inputSpecs() const override;
  std::vector<PhTensorSpec> outputSpecs() const override;
  PhTensorMap run(const PhTensorMap &inputs) override;
};
