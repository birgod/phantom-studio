#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// The shape a geometry graph makes (PhScene3dPreview::openGeometryGraph).
class PH_API PhGeometryGraphPreviewProvider : public PhPreviewProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGeometryGraphPreviewProvider();
  ~PhGeometryGraphPreviewProvider() override;
  std::string surface() const override { return "solid"; }
  uint32_t version() const override { return kPh3dPreviewVersion; }
  // The asset is resolved through the shared servers.
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};
