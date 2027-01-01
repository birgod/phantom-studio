#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "os/PhCursor.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/PhTransformGizmoMode.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhGpuCommandBuffer;
class PhCameraComponent3d;

class PH_API PhTransformGizmoComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTransformGizmoComponent3d();
  ~PhTransformGizmoComponent3d() override;

  PhTransformGizmoComponent3d(const PhTransformGizmoComponent3d &) = delete;
  PhTransformGizmoComponent3d &
  operator=(const PhTransformGizmoComponent3d &) = delete;
  PhTransformGizmoComponent3d(PhTransformGizmoComponent3d &&) = delete;
  PhTransformGizmoComponent3d &
  operator=(PhTransformGizmoComponent3d &&) = delete;

  // The editor's whole selection. A drag moves all of it, the gizmo's own node
  // included, by one world-space change: a move, or a turn or stretch about
  // the pivot.
  void setSelection(std::vector<std::string> objectIds);
  // Where the handles stand: the median of the selected nodes' origins (the
  // gizmo's own node alone when nothing else is selected). A turn or stretch
  // is about this point.
  PhVector3f pivot() const;
  void setMode(PhTransformGizmoMode mode);
  PhTransformGizmoMode mode() const;
  bool isDragging() const;
  PhCursorShape desiredCursor() const;
  // The handle under the pointer, which is drawn lit up; less than 0 for none.
  int highlightedHandle() const;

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
