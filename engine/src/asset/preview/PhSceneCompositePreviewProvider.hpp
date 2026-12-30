#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Thumbnails for saved 2D scenes (PhSceneComposite): load the .scene and
// composite its canvases offscreen, framed on the primary canvas. Runs on the
// main thread (needsMainThread) because loading resolves resource references
// through the shared servers and the render uses the GPU.
class PH_API PhSceneCompositePreviewProvider : public PhPreviewProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  std::string surface() const override { return "image"; }
  PhSceneCompositePreviewProvider();
  ~PhSceneCompositePreviewProvider() override;
  bool needsMainThread() const override { return true; }
  uint32_t version() const override { return 2; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};
