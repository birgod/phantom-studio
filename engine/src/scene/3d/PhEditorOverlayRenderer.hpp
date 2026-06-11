#pragma once

#include "PhApi.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <memory>

class PhGpuCommandBuffer;
class PhNode3d;
class PhCameraComponent3d;

class PH_API PhEditorOverlayRenderer {
public:
  PhEditorOverlayRenderer();
  ~PhEditorOverlayRenderer();

  PhEditorOverlayRenderer(const PhEditorOverlayRenderer &) = delete;
  PhEditorOverlayRenderer &operator=(const PhEditorOverlayRenderer &) = delete;

  // Traverse root, build and render camera/light overlays.
  // activeCamera is excluded from the frustum visualization.
  void render(PhGpuCommandBuffer &cb, const PhMatrix4f &viewProjection,
              const PhVector3f &camPos, float viewportWidth,
              float viewportHeight, PhNode3d *root,
              const PhCameraComponent3d *activeCamera = nullptr);

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
