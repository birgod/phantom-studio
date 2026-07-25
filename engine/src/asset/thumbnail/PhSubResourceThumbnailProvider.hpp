#pragma once

#include "PhThumbnailProvider.hpp"

// Thumbnails for container subresources — synthetic assets whose id is
// "<containerId>#<localId>" (mesh:/mat:/tex: fragments of a 3D scene
// container). Resolves the published subresource through the shared servers
// (main thread) and renders it: textures by their CPU image, materials on the
// preview sphere, meshes on a neutral material. Dispatched on asset identity
// rather than type (see PhThumbnailServer), so it is registered on its own.
class PH_API PhSubResourceThumbnailProvider : public PhThumbnailProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSubResourceThumbnailProvider();
  ~PhSubResourceThumbnailProvider() override;
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};
