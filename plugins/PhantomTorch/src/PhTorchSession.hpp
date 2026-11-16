#pragma once

#include <ml/PhMlBackend.hpp>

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

  // Whether this libtorch can run on the device here and now (Cuda: a CUDA or
  // ROCm build with a GPU it can use; Metal: MPS). Auto and Cpu always can.
  static bool deviceAvailable(PhMlDevice device);
  ~PhTorchSession() override;

  bool isValid() const override;
  std::vector<PhTensorSpec> inputSpecs() const override;
  std::vector<PhTensorSpec> outputSpecs() const override;
  PhTensorMap run(const PhTensorMap &inputs) override;
};
