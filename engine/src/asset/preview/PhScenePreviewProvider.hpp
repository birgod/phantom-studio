#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Thumbnails for saved 3D scenes (PhScene3d): render the .scene offscreen from
// its own camera (or a framing camera when it has none). Runs on the main
// thread (needsMainThread) because loading resolves resource references
// through the shared servers and the render uses the GPU. 2D and graph scenes
// are out of scope for now (they keep their icon).
class PH_API PhScenePreviewProvider : public PhPreviewProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  std::string surface() const override { return "image"; }
  uint32_t version() const override { return kPh3dPreviewVersion; }
  PhScenePreviewProvider();
  ~PhScenePreviewProvider() override;
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};
