#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Thumbnails for 3D scene containers (glb/gltf/fbx/obj): one-shot render of a
// PhScene3dPreview session at its default 3/4 view.
class PH_API PhScene3dPreviewProvider : public PhPreviewProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  std::string surface() const override { return "scene3d"; }
  uint32_t version() const override { return kPh3dPreviewVersion; }
  PhScene3dPreviewProvider();
  ~PhScene3dPreviewProvider() override;
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};
