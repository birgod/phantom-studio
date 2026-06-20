#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhEvent.hpp"
#include "PhVector.hpp"
#include <memory>

// Blender-style orbit/pan/zoom camera controller as a scene component.
// Attach to a PhNode3d that owns a PhCameraComponent3d.
//
// Controls:
//   LMB drag              → orbit around pivot
//   MMB drag / Shift+LMB  → pan
//   Scroll wheel          → dolly zoom
//
// Press events are never consumed (return false) so other components can
// also react. Move events are consumed only while actively dragging.
// Event priority vs. PhGizmoComponent3d is handled by PhScene3d's
// priority handler mechanism — the gizmo is registered there and runs
// before the normal tree traversal that reaches this component.
class PH_API PhCameraControllerComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCameraControllerComponent3d();
  ~PhCameraControllerComponent3d() override;

  PhCameraControllerComponent3d(const PhCameraControllerComponent3d &) = delete;
  PhCameraControllerComponent3d &
  operator=(const PhCameraControllerComponent3d &) = delete;

  void setTarget(const PhVector3f &pos);
  // Current orbit pivot. Lazily initializes the target from the node's
  // position/forward if it has not been set yet, so a freshly attached
  // controller still reports a sensible pivot (used to persist editor views).
  PhVector3f getTarget();
  void setInputActive(bool active);
  bool isInputActive() const;

  bool onEvent(const PhEvent &event) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  bool onMouseButton(const PhMouseButtonEvent &e);
  bool onMouseMove(const PhMouseMoveEvent &e);
  bool onMouseScroll(const PhMouseScrollEvent &e);
  bool onViewportResize(const PhViewportResizeEvent &e);

  void beginDrag(PhMouseButtonEvent::Button button, uint32_t modifiers,
                 float x, float y);
  void resetDrag();
  void applyDragDelta(float x, float y);
  void applyOrbit(float dx, float dy);
  void applyPan(float dx, float dy);
  void applyZoom(float delta);
  void initTarget();
  void lookAtTarget();
  void updateAspectRatio();
};
