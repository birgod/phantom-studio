#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Thumbnails for material assets (PhMaterial3dResource and derived): render
// the shared, already-loaded resource on a preview sphere. Runs on the main
// thread (needsMainThread) because it resolves the material through the
// shared asset/resource servers.
class PH_API PhMaterialPreviewProvider : public PhPreviewProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  std::string surface() const override { return "material"; }
  uint32_t version() const override { return kPh3dPreviewVersion; }
  PhMaterialPreviewProvider();
  ~PhMaterialPreviewProvider() override;
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};
