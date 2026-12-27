#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <span>

class PhGpuCommandBuffer;
class PhComponent3d;
class PhNode3d;
class PhCameraComponent3d;

class PH_API PhEditorOverlayRenderer {
public:
  PhEditorOverlayRenderer();
  ~PhEditorOverlayRenderer();

  PhEditorOverlayRenderer(const PhEditorOverlayRenderer &) = delete;
  PhEditorOverlayRenderer &operator=(const PhEditorOverlayRenderer &) = delete;

  // Build and render what `components`, in this order, show of themselves:
  // camera and light overlays.
  // viewCamera is excluded from the frustum visualization.
  void render(PhGpuCommandBuffer &cb, const PhMatrix4f &viewProjection,
              const PhVector3f &camPos, float viewportWidth,
              float viewportHeight, std::span<PhComponent3d *const> components,
              const PhCameraComponent3d *viewCamera = nullptr,
              std::span<PhNode3d *const> selectedNodes = {});

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
