#pragma once

#include "PhApi.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <memory>

class PhGpuCommandBuffer;

enum class GizmoMode { Translate, Rotate, Scale };

class PH_API PhGizmoRenderer {
public:
  PhGizmoRenderer();
  ~PhGizmoRenderer();

  PhGizmoRenderer(const PhGizmoRenderer &) = delete;
  PhGizmoRenderer &operator=(const PhGizmoRenderer &) = delete;

  void setMode(GizmoMode mode);
  GizmoMode getMode() const;

  // Returns axis index hit (0=X, 1=Y, 2=Z) or -1 if no hit.
  // rayOrigin/rayDir are world-space. gizmoPos is world position.
  int hitTest(const PhVector3f &rayOrigin, const PhVector3f &rayDir,
              const PhVector3f &gizmoPos, const PhVector3f &camPos) const;

  // Returns world-space parameter t along the given axis at the closest point
  // to the ray. Used to compute drag delta for Translate and Scale modes.
  float axisParam(const PhVector3f &rayOrigin, const PhVector3f &rayDir,
                  const PhVector3f &gizmoPos, int axis) const;

  // Returns the angle (radians) of the ray-ring-plane intersection relative to
  // the ring tangent basis. Used for Rotate mode drag.
  float angleParam(const PhVector3f &rayOrigin, const PhVector3f &rayDir,
                   const PhVector3f &gizmoPos, int axis) const;

  // Must be called outside any render pass (e.g. from setGizmoNode).
  // Builds static per-axis position geometry on the GPU.
  bool buildGeometry();

  // highlightAxis: 0=X, 1=Y, 2=Z, -1=none (yellow on highlighted axis)
  void render(PhGpuCommandBuffer &cb, const PhMatrix4f &vp,
              const PhVector3f &gizmoPos, const PhVector3f &camPos,
              int highlightAxis = -1);

  void invalidate();

private:
  bool ensurePipeline();

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
