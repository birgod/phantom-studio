#pragma once

#include <PhMlBackend.hpp>
#include <memory>

// A resident TorchScript model. Wraps a torch::jit::Module, exposes its
// forward-argument names as input specs, and runs inference converting
// PhTensor <-> at::Tensor. TorchScript carries no output names, so outputs are
// keyed "output0", "output1", ... (and output shapes are only known after a
// run). All torch types stay in the .cpp (pimpl) so the vendor header never
// leaks.
class PhTorchSession : public PhMlSession {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhTorchSession(const PhModelDesc &desc);
  ~PhTorchSession() override;

  bool isValid() const override;
  std::vector<PhTensorSpec> inputSpecs() const override;
  std::vector<PhTensorSpec> outputSpecs() const override;
  PhTensorMap run(const PhTensorMap &inputs) override;
};
