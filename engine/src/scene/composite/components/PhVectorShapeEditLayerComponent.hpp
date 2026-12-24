#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhShapeEditLayerComponent.hpp"

#include <cstdint>
#include <memory>

class PhGpuCommandBuffer;
class PhVectorShapeLayerComponent;
class PhVectorShape2d;

// Edits the polygon outline of a sibling PhVectorShapeLayerComponent: draws the
// outline + draggable point handles. Dragging moves points, a click on
// an edge inserts one, a drag inside moves the whole shape, and Delete removes
// the selection. Every change is one undoable edit of "vectorShape".
class PH_API PhVectorShapeEditLayerComponent
    : public PhShapeEditLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVectorShapeEditLayerComponent();
  ~PhVectorShapeEditLayerComponent() override;

  PhVectorShapeEditLayerComponent(const PhVectorShapeEditLayerComponent &) =
      delete;
  PhVectorShapeEditLayerComponent &
  operator=(const PhVectorShapeEditLayerComponent &) = delete;

  bool hasTarget() const override;
  bool isDragging() const override;
  bool hasSelection() const override;
  PhCursorShape desiredCursor() const override;
  void nudgeSelection(float worldDx, float worldDy) override;
  // Removes the selected outline points, keeping at least a triangle,
  // or the two ends of an open outline.
  void removeSelection() override;

  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;

protected:
  void onStop() override;

  std::vector<PhVector2f> controlPoints() const override;
  void selectPoints(std::vector<int> indices, bool add) override;
  bool onMouseButton(const PhMouseButtonEvent &event) override;
  bool onMouseMove(const PhMouseMoveEvent &event) override;

private:
  PhVectorShapeLayerComponent *maskComponent() const;

  // Segment to insert after (returns insert index) when the cursor is near an
  // edge, plus the projected local point; -1 when no edge is close enough.
  int hitEdge(const PhVector2f &viewportMouse, PhVector2f &localOut) const;
  // True when a local-space point is inside the outline (whole-shape drag).
  bool containsLocal(const PhVector2f &local) const;

  void commitMask(const PhVectorShape2d &before, uint64_t mergeKey = 0);
};
