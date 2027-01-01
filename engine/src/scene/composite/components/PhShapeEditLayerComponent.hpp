#pragma once

#include "event/PhEvent.hpp"
#include "math/PhVector.hpp"
#include "os/PhCursor.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <cstddef>
#include <vector>

// Base for the editor overlays that edit a sibling component's shape by
// dragging its control points (the warp lattice, the vector-shape outline).
//
// The node carries at most one shape provider (PhComponentRules), so the editor
// attaches exactly one of these -- resolved from that provider's
// PhMeta::EditComponent -- and the viewport drives it through this interface
// without knowing which editor it got.
//
// Shared here: event dispatch, the [0,1]-local <-> viewport/world conversions,
// point hit testing, and snapping. Selection, drag state and drawing stay in
// each subclass: their gestures genuinely differ (edge insertion and
// whole-shape dragging exist in one and not the other) and are not worth
// forcing into one.
class PH_API PhShapeEditLayerComponent : public PhLayerComponent {
public:
  // True when the node actually carries the component this overlay edits.
  // False makes the overlay inert (nothing drawn, no events consumed).
  virtual bool hasTarget() const = 0;

  virtual bool isDragging() const = 0;
  virtual bool hasSelection() const = 0;
  virtual PhCursorShape desiredCursor() const = 0;
  // What is drawn lit up under the pointer, as a number of its own; 0 for
  // nothing. A view draws the scene again when a move changes it.
  virtual size_t highlighted() const = 0;

  // Moves the selected points by a world-space delta (arrow keys), committing
  // consecutive nudges as one undo step.
  virtual void nudgeSelection(float worldDx, float worldDy) = 0;
  // Removes the selected points (Delete). No-op where the count is fixed.
  virtual void removeSelection() {}
  // Marquee: selects the control points inside the viewport rectangle between
  // two corners, adding them to the selection when `add` (Ctrl).
  void selectPointsInRect(const PhVector2f &viewportCorner0,
                          const PhVector2f &viewportCorner1, bool add);

  // Two clicks at one place of the viewport, after the events of the first.
  // False when there is nothing there for them.
  bool doubleClick(const PhVector2f &viewportMouse);

  bool onEvent(const PhEvent &event) final;

protected:
  // Control points in the node's [0,1] local frame, in index order.
  virtual std::vector<PhVector2f> controlPoints() const = 0;

  // Take `indices` as the selected points, or add them to it.
  virtual void selectPoints(std::vector<int> indices, bool add) = 0;

  virtual bool onMouseButton(const PhMouseButtonEvent &event) = 0;
  virtual bool onMouseMove(const PhMouseMoveEvent &event) = 0;
  virtual bool onDoubleClick(const PhVector2f & /*viewportMouse*/) {
    return false;
  }

  // The node's [0,1] local frame (the same one the sprite/warp unit quad lives
  // in) mapped through the render matrix to world, and on to viewport pixels.
  PhVector2f localToWorld(const PhVector2f &local) const;
  PhVector2f worldToLocal(const PhVector2f &world) const;
  PhVector2f localToViewport(const PhVector2f &local) const;
  PhVector2f viewportToLocal(float viewportX, float viewportY) const;
  PhVector2f worldVectorToLocal(const PhVector2f &worldDelta) const;

  // Index of the control point under the cursor, or -1.
  int hitTest(const PhVector2f &viewportMouse) const;

  // Pulls a local point onto the nearest snap line per axis within a pixel
  // threshold (phCollectLayerSnapLines says which lines, and holds the scene's
  // snap switch). Returned unchanged when `disableSnap` -- Alt, the per-drag
  // escape hatch -- or when nothing is offering a line.
  //
  // Here rather than in each editor because both drag control points across
  // the same surface: an outline corner and a warp corner want the canvas edge
  // for the same reason, and one reach means one behaviour.
  PhVector2f snapLocalToLines(const PhVector2f &local, bool disableSnap) const;
};
