#pragma once

#include "PhThumbnailProvider.hpp"

// Thumbnails for 3D scene containers (glb/gltf/fbx/obj): one-shot render of a
// PhScene3dPreview session at its default 3/4 view.
class PH_API PhScene3dThumbnailProvider : public PhThumbnailProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScene3dThumbnailProvider();
  ~PhScene3dThumbnailProvider() override;

  bool canHandle(const std::string &typeName) const override;
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};
