#pragma once

#include "PhThumbnailProvider.hpp"

// Thumbnails for saved 3D scenes (PhScene3d): render the .scene offscreen from
// its own camera (or a framing camera when it has none). Runs on the main
// thread (needsMainThread) because loading resolves resource references
// through the shared servers and the render uses the GPU. 2D and graph scenes
// are out of scope for now (they keep their icon).
class PH_API PhSceneThumbnailProvider : public PhThumbnailProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSceneThumbnailProvider();
  ~PhSceneThumbnailProvider() override;

  bool canHandle(const PhAsset &asset) const override;
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};
