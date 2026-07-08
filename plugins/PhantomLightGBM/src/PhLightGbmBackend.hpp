#pragma once

#include <PhMlBackend.hpp>

// LightGBM backend (name "lightgbm"), registered with PhMlServer. Loads saved
// gradient-boosting text models (.txt / .model / .lgb) for tabular inference.
// CPU only. Training (LGBM_BoosterUpdate) is a future addition on top of this.
class PhLightGbmBackend : public PhMlBackend {
public:
  std::string name() const override { return "lightgbm"; }
  std::string displayName() const override { return "LightGBM"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".txt", ".model", ".lgb"};
  }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &desc) override;
};
