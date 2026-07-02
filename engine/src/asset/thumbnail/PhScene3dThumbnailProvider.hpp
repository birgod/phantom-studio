#pragma once

#include "PhThumbnailProvider.hpp"

// Thumbnails for 3D scene containers (glb/gltf/fbx/obj): load the file into a
// private container, instantiate its node hierarchy in a throwaway scene,
// frame the world bounds with a 3/4-view camera and render offscreen. GPU work
// is serialized with the runtime loop threads via
// PhSceneRuntime::gpuRenderMutex(); everything else is private to the worker.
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
