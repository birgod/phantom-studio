#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhShapeEditLayerComponent.hpp"

#include <cstdint>
#include <memory>

class PhGpuCommandBuffer;
class PhShapeLayerComponent;
class PhVectorShape2d;

// Edits the path of a sibling PhShapeLayerComponent that is one: draws the
// outline + draggable points, and the Bezier handles of the selected ones.
// Dragging moves points, a click on an edge inserts one, a drag inside moves
// the whole shape, and Delete removes the selection. A double-click on a point
// makes a corner round or a round one a corner. The handles of a round point
// stay opposite one another unless Alt is held. Every change is one undoable
// edit, with which the layer goes along (PhEditPathCommand).
class PH_API PhPathEditLayerComponent : public PhShapeEditLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPathEditLayerComponent();
  ~PhPathEditLayerComponent() override;

  PhPathEditLayerComponent(const PhPathEditLayerComponent &) = delete;
  PhPathEditLayerComponent &
  operator=(const PhPathEditLayerComponent &) = delete;

  bool hasTarget() const override;
  bool isDragging() const override;
  bool hasSelection() const override;
  PhCursorShape desiredCursor() const override;
  size_t highlighted() const override;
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
  bool onDoubleClick(const PhVector2f &viewportMouse) override;

private:
  PhShapeLayerComponent *maskComponent() const;

  // The segment the cursor is near, and how far along it (0 to 1); -1 when
  // none is close enough.
  int hitEdge(const PhVector2f &viewportMouse, float &at) const;
  // Finds the point or the handle under the cursor.
  void updateHot(const PhVector2f &viewportMouse);
  // The handle being dragged that far from where it was; `alone` leaves the
  // one opposite where it is.
  void dragHandle(const PhVector2f &localDelta, bool alone);
  // True when a local-space point is inside the outline (whole-shape drag).
  bool containsLocal(const PhVector2f &local) const;

  void commitMask(const PhVectorShape2d &before, uint64_t mergeKey = 0);
};
