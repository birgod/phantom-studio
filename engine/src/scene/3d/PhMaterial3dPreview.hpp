#pragma once

#include "PhApi.hpp"
#include <memory>

class PhImage;
class PhMaterial3dResource;

// Offscreen material ball: renders a material on a unit sphere with the
// default preview lighting. The scene/camera/renderer are built once and
// reused; only the material slot changes per render. Must run on the thread
// that owns the material (the editor main thread for shared resources); GPU
// work locks PhSceneRuntime::gpuRenderMutex().
class PH_API PhMaterial3dPreview {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMaterial3dPreview();
  ~PhMaterial3dPreview();

  PhMaterial3dPreview(const PhMaterial3dPreview &) = delete;
  PhMaterial3dPreview &operator=(const PhMaterial3dPreview &) = delete;

  // Render into a size x size RGBA frame (null on failure).
  std::shared_ptr<PhImage>
  render(const std::shared_ptr<PhMaterial3dResource> &material, int size);
};
