#pragma once

#include "PhApi.hpp"
#include "PhShapeEditComponent2d.hpp"
#include <cstdint>
#include <memory>

class PhGpuCommandBuffer;
class PhVectorShapeComponent2d;
class PhVectorShape2d;

// Edits the polygon outline of a sibling PhVectorShapeComponent2d: draws the
// closed outline + draggable point handles. Dragging moves points, a click on
// an edge inserts one, a drag inside moves the whole shape, and Delete removes
// the selection. Every change is one undoable edit of "vectorShape".
class PH_API PhVectorShapeEditComponent2d : public PhShapeEditComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVectorShapeEditComponent2d();
  ~PhVectorShapeEditComponent2d() override;

  PhVectorShapeEditComponent2d(const PhVectorShapeEditComponent2d &) = delete;
  PhVectorShapeEditComponent2d &
  operator=(const PhVectorShapeEditComponent2d &) = delete;

  bool hasTarget() const override;
  bool isDragging() const override;
  bool hasSelection() const override;
  PhCursorShape desiredCursor() const override;
  void nudgeSelection(float worldDx, float worldDy) override;
  // Removes the selected outline points, keeping at least a triangle.
  void removeSelection() override;

  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;

protected:
  void onStop() override;

  std::vector<PhVector2f> controlPoints() const override;
  void selectPoints(std::vector<int> indices, bool add) override;
  bool onMouseButton(const PhMouseButtonEvent &event) override;
  bool onMouseMove(const PhMouseMoveEvent &event) override;

private:
  PhVectorShapeComponent2d *maskComponent() const;

  // Segment to insert after (returns insert index) when the cursor is near an
  // edge, plus the projected local point; -1 when no edge is close enough.
  int hitEdge(const PhVector2f &viewportMouse, PhVector2f &localOut) const;
  // True when a local-space point is inside the outline (whole-shape drag).
  bool containsLocal(const PhVector2f &local) const;

  void commitMask(const PhVectorShape2d &before, uint64_t mergeKey = 0);
};
