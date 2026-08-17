#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhCursor.hpp"
#include "PhEvent.hpp"
#include "PhMatrix.hpp"
#include "PhRect.hpp"
#include "PhVector.hpp"
#include <memory>
#include <optional>
#include <vector>

class PhGpuCommandBuffer;

enum class PhTransformGizmoHandle2d {
  None,
  Body,
  TL,
  TC,
  TR,
  ML,
  MR,
  BL,
  BC,
  BR,
  RotateHandle,
};

class PH_API PhTransformGizmoComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTransformGizmoComponent2d();
  ~PhTransformGizmoComponent2d() override;

  PhTransformGizmoComponent2d(const PhTransformGizmoComponent2d &) = delete;
  PhTransformGizmoComponent2d &
  operator=(const PhTransformGizmoComponent2d &) = delete;

  bool isDragging() const;
  PhTransformGizmoHandle2d getHighlightHandle() const;
  PhCursorShape desiredCursor() const;

  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;
  bool onEvent(const PhEvent &event) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void invalidateGpu();

  struct HandlePositions {
    PhVector2f tl, tc, tr, ml, mr, bl, bc, br, rot;
    bool valid = false;
  };

  // Handles are computed in the node's parent-local frame; all editing math is
  // expressed in that frame so nested nodes inherit the parent transform.
  HandlePositions computeHandlesLocal() const;
  HandlePositions computeHandlesViewport() const;

  bool hitHandle(const PhVector2f &vpMouse, const PhVector2f &handleVp) const;
  PhTransformGizmoHandle2d hitTestGizmo(const PhVector2f &vpMouse) const;

  PhVector2f viewportToCanvas(float vpX, float vpY) const;
  PhVector2f canvasToViewport(float cx, float cy) const;
  PhVector2f rotateLocal(float lx, float ly, float deg) const;

  // Parent world frame and conversions between canvas and parent-local space.
  PhMatrix4f parentWorldMatrix() const;
  PhVector2f localToCanvas(const PhVector2f &p) const;
  PhVector2f canvasToLocal(const PhVector2f &p) const;
  PhVector2f viewportToLocal(float vpX, float vpY) const;
  PhVector2f localToViewport(const PhVector2f &p) const;

  bool onMouseButton(const PhMouseButtonEvent &e);
  bool onMouseMove(const PhMouseMoveEvent &e);
  void applyResize(float canvasMouseX, float canvasMouseY, bool keepAspect);
  // Pull the dragged node onto the lines worth landing on: the containing
  // canvas's edges, and every guide line in the scene. One reach for both, so
  // a snap feels like one behaviour rather than two that disagree.
  void snapMoveToGuides();
  // The lines a drag can land on, in canvas space.
  void collectSnapLines(std::vector<float> &outX,
                        std::vector<float> &outY) const;
  // World-space AABB of the canvas containing the gizmo's node, if any.
  std::optional<PhRectf> containingCanvasBounds() const;
};
