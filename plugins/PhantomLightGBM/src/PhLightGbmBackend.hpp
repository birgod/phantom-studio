#pragma once

#include <ml/PhMlBackend.hpp>

// LightGBM backend (name "lightgbm"), registered with PhProviderServer. Loads
// saved gradient-boosting text models (.txt / .model / .lgb) for tabular
// inference and trains new ones via PhLightGbmTrainer. CPU only.
class PhLightGbmBackend : public PhMlBackend {
public:
  std::string name() const override { return "lightgbm"; }
  std::string displayName() const override { return "LightGBM"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".txt", ".model", ".lgb"};
  }
  bool supportsTraining() const override { return true; }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &desc) override;
  std::unique_ptr<PhMlTrainer> createTrainer() override;
};
