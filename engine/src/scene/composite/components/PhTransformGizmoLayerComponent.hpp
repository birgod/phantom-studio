#pragma once

#include "event/PhEvent.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "os/PhCursor.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhGpuCommandBuffer;

enum class PhTransformGizmoLayerHandle {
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

class PH_API PhTransformGizmoLayerComponent : public PhLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTransformGizmoLayerComponent();
  ~PhTransformGizmoLayerComponent() override;

  PhTransformGizmoLayerComponent(const PhTransformGizmoLayerComponent &) =
      delete;
  PhTransformGizmoLayerComponent &
  operator=(const PhTransformGizmoLayerComponent &) = delete;

  // The editor's whole selection. Moving or turning moves and turns all of it
  // with the gizmo's node (a resize stays the gizmo node's own), and a press on
  // any of it drags the lot.
  void setSelection(std::vector<std::string> objectIds);
  bool isDragging() const;
  // Whether the last press it took was on a body (a move) rather than on a
  // handle. Kept after the release: the editor asks once the press has come
  // back from the scene, and a quick click is over by then.
  bool pressedBody() const;
  PhTransformGizmoLayerHandle highlightHandle() const;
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
    bool turns = true; // or there is no knob
    bool valid = false;
  };

  // Handles are computed in the node's parent-local frame; all editing math is
  // expressed in that frame so nested nodes inherit the parent transform.
  HandlePositions computeHandlesLocal() const;
  HandlePositions computeHandlesViewport() const;

  bool hitHandle(const PhVector2f &vpMouse, const PhVector2f &handleVp) const;
  PhTransformGizmoLayerHandle hitTestGizmo(const PhVector2f &vpMouse) const;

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
  void applyResize(float canvasMouseX, float canvasMouseY, bool keepAspect,
                   bool snap);
  // Pull the dragged node onto the lines worth landing on
  // (phCollectLayerSnapLines says which). One reach for all of them, so a snap
  // feels like one behaviour rather than several that disagree.
  void snapMoveToLines();
  // The smallest canvas-space move that puts an edge or the middle of
  // `bounds` on a line; zero when none is within reach.
  PhVector2f moveSnapDelta(const PhRectf &bounds) const;
  // A drag of several selected nodes as one: moved, turned about the middle of
  // their box, or scaled about the side opposite the handle.
  void dragGroup(const PhVector2f &canvasMouse, uint32_t modifiers);
  // World-space AABB of the canvas containing the gizmo's node, if any.
  std::optional<PhRectf> containingCanvasBounds() const;
};
