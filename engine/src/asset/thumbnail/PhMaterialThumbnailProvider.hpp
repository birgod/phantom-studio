#pragma once

#include "PhThumbnailProvider.hpp"

// Thumbnails for material assets (PhMaterial3dResource and derived): render
// the shared, already-loaded resource on a preview sphere. Runs on the main
// thread (needsMainThread) because it resolves the material through the
// shared asset/resource servers.
class PH_API PhMaterialThumbnailProvider : public PhThumbnailProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMaterialThumbnailProvider();
  ~PhMaterialThumbnailProvider() override;

  bool canHandle(const std::string &typeName) const override;
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};
