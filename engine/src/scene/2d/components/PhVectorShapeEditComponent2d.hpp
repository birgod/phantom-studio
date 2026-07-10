#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhCursor.hpp"
#include "PhEvent.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <memory>

class PhGpuCommandBuffer;
class PhVectorShapeComponent2d;
class PhVectorShape2d;

// Editor-only overlay that edits the polygon outline of a sibling
// PhVectorShapeComponent2d on the same node. Mirrors PhWarpEditComponent2d: a priority
// event handler drawn as an overlay, mutually exclusive with the gizmo via the
// editor tool mode. Draws the closed outline + draggable point handles; drag
// moves points, a click on an edge inserts a point, Delete removes the
// selection. Every change is one undoable property edit on "vectorShape".
class PH_API PhVectorShapeEditComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVectorShapeEditComponent2d();
  ~PhVectorShapeEditComponent2d() override;

  PhVectorShapeEditComponent2d(const PhVectorShapeEditComponent2d &) = delete;
  PhVectorShapeEditComponent2d &operator=(const PhVectorShapeEditComponent2d &) = delete;

  bool isDragging() const;
  PhCursorShape desiredCursor() const;
  bool hasSelection() const;

  // Moves the selected outline points by a world-space delta (arrow keys).
  void nudgeSelection(float worldDx, float worldDy);
  // Removes the selected outline points (Delete), keeping at least a triangle.
  void removeSelection();

  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;
  bool onEvent(const PhEvent &event) override;

protected:
  void onStop() override;

private:
  PhVectorShapeComponent2d *maskComponent() const;

  PhVector2f localToViewport(const PhVector2f &local) const;
  PhVector2f viewportToLocal(float vpX, float vpY) const;
  PhVector2f worldVectorToLocal(const PhVector2f &worldDelta) const;

  // Grid index of the outline point under the cursor, or -1.
  int hitTest(const PhVector2f &vpMouse) const;
  // Segment to insert after (returns insert index) when the cursor is near an
  // edge, plus the projected local point; -1 when no edge is close enough.
  int hitEdge(const PhVector2f &vpMouse, PhVector2f &localOut) const;
  // True when a local-space point is inside the outline (whole-shape drag).
  bool containsLocal(const PhVector2f &local) const;

  void commitMask(const PhVectorShape2d &before, uint64_t mergeKey = 0);

  bool onMouseButton(const PhMouseButtonEvent &e);
  bool onMouseMove(const PhMouseMoveEvent &e);
};
