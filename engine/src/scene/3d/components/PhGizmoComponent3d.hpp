#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhCursor.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <memory>

class PhGpuCommandBuffer;
class PhCameraComponent3d;

enum class GizmoMode { Translate, Rotate, Scale };

class PH_API PhGizmoComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGizmoComponent3d();
  ~PhGizmoComponent3d() override;

  PhGizmoComponent3d(const PhGizmoComponent3d &) = delete;
  PhGizmoComponent3d &operator=(const PhGizmoComponent3d &) = delete;
  PhGizmoComponent3d(PhGizmoComponent3d &&) = delete;
  PhGizmoComponent3d &operator=(PhGizmoComponent3d &&) = delete;

  void setMode(GizmoMode mode);
  GizmoMode getMode() const;
  bool isDragging() const;
  PhCursorShape desiredCursor() const;

  void setView(PhCameraComponent3d *camera, uint32_t viewportWidth,
               uint32_t viewportHeight);
  void render(PhGpuCommandBuffer &cb, const PhMatrix4f &viewProjection,
              const PhVector3f &cameraPosition, float viewportWidth,
              float viewportHeight);

  bool onEvent(const PhEvent &event) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void invalidateGpu();

  std::pair<PhVector3f, PhVector3f> computeRay(float screenX,
                                               float screenY) const;
  // Camera-aligned orthographic view-projection centered on the gizmo, plus the
  // world scale that maps the gizmo to a constant on-screen pixel size. Shared
  // by rendering and picking so both stay consistent (constant size, no
  // perspective foreshortening — Blender-like).
  void gizmoView(const PhVector3f &gizmoPos, PhMatrix4f &outVP,
                 float &outScale) const;
  bool onMouseButton(const struct PhMouseButtonEvent &e);
  bool onMouseMove(const struct PhMouseMoveEvent &e);
};
