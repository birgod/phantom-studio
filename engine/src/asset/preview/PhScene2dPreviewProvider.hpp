#pragma once

#include "PhPreviewProvider.hpp"

// Thumbnails for saved 2D scenes (PhScene2d): load the .scene and composite
// its canvases offscreen, framed on the primary canvas. Runs on the main
// thread (needsMainThread) because loading resolves resource references
// through the shared servers and the render uses the GPU.
class PH_API PhScene2dPreviewProvider : public PhPreviewProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  std::string surface() const override { return "image"; }
  PhScene2dPreviewProvider();
  ~PhScene2dPreviewProvider() override;
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};
