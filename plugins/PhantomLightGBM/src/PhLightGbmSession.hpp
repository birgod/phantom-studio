#pragma once

#include <ml/PhMlBackend.hpp>

#include <memory>

// A resident LightGBM model (gradient-boosted trees for tabular data). Wraps a
// LightGBM BoosterHandle loaded from a saved text model. Inference takes one
// feature matrix input ("input", shape [-1, numFeature]) and produces one
// prediction output ("output", shape [-1, numClass], Float64). The LightGBM C
// API stays in the .cpp (pimpl) so the vendor header never leaks.
class PhLightGbmSession : public PhMlSession {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhLightGbmSession(const PhModelDesc &desc);
  ~PhLightGbmSession() override;

  bool isValid() const override;
  std::vector<PhTensorSpec> inputSpecs() const override;
  std::vector<PhTensorSpec> outputSpecs() const override;
  PhTensorMap run(const PhTensorMap &inputs) override;
};
