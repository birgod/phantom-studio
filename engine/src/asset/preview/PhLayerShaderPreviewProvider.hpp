#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Thumbnails for layer shaders: what one does to a made-up picture
// (PhLayerShaderPreview). On the main thread, as a material's: the shader is
// the shared one.
class PH_API PhLayerShaderPreviewProvider : public PhPreviewProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLayerShaderPreviewProvider();
  ~PhLayerShaderPreviewProvider() override;
  std::string surface() const override { return "image"; }
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};
