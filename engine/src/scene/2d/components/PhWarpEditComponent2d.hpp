#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhCursor.hpp"
#include "PhEvent.hpp"
#include "PhMatrix.hpp"
#include "PhRect.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <memory>
#include <optional>

class PhGpuCommandBuffer;
class PhWarpComponent2d;
class PhWarp2d;

// Editor-only overlay that edits the warp control grid of a sibling
// PhWarpComponent2d on the same node. Mirrors PhTransformGizmoComponent2d:
// registered as a priority event handler and drawn as an overlay; mutually
// exclusive with the gizmo via the editor tool mode. Draws the control lattice
// + draggable point handles and commits each drag as one undoable property
// edit.
class PH_API PhWarpEditComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWarpEditComponent2d();
  ~PhWarpEditComponent2d() override;

  PhWarpEditComponent2d(const PhWarpEditComponent2d &) = delete;
  PhWarpEditComponent2d &operator=(const PhWarpEditComponent2d &) = delete;

  bool isDragging() const;
  PhCursorShape desiredCursor() const;
  bool hasSelection() const;

  // Moves the currently selected control points by a world-space delta and
  // commits one undo step. Driven by the editor's arrow-key handling.
  void nudgeSelection(float worldDx, float worldDy);

  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;
  bool onEvent(const PhEvent &event) override;

protected:
  void onStop() override;

private:
  PhWarpComponent2d *warpComponent() const;

  // [0,1] node-local control space <-> viewport pixels / world.
  PhVector2f localToViewport(const PhVector2f &local) const;
  PhVector2f viewportToLocal(float vpX, float vpY) const;
  PhVector2f localToWorld(const PhVector2f &local) const;
  PhVector2f worldVectorToLocal(const PhVector2f &worldDelta) const;

  // Returns the grid index of the control point under the cursor, or -1.
  int hitTest(const PhVector2f &vpMouse) const;

  // World-space AABB of the containing canvas, if any.
  std::optional<PhRectf> containingCanvasBounds() const;
  // Snaps a local point to the canvas edges (per axis) within a pixel
  // threshold; returns it unchanged when Alt disables snapping or no canvas.
  PhVector2f snapLocalToCanvas(const PhVector2f &local, bool disableSnap) const;

  // Commits the change since `before` as one undo step. A non-zero mergeKey
  // collapses consecutive commits (e.g. arrow-key repeats) into one.
  void commitWarp(const PhWarp2d &before, uint64_t mergeKey = 0);

  bool onMouseButton(const PhMouseButtonEvent &e);
  bool onMouseMove(const PhMouseMoveEvent &e);
};
