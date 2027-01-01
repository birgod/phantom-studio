#pragma once

#include "event/PhEvent.hpp"
#include "os/PhCursor.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"
#include "scene/PhTransformGizmoMode.hpp"

#include <memory>
#include <string>
#include <vector>

class PhScene2d;

// What a press on the gizmo took hold of.
enum class PhTransformGizmo2dHandle {
  None,
  X,      // translate / scale along world x
  Y,      // translate / scale along world y
  Plane,  // the square between the axes: free move / uniform scale
  Center, // the middle circle: free move
  Ring,   // rotate
  Outer,  // the outer circle in scale mode: uniform scale
  Body,   // a selected node's body: free move
};

// The editor's transform tool in a 2D scene, drawn like the 3D one seen down
// its z axis: the same colours, proportions and constant size on screen.
// Translate has an arrow per world axis and the plane square, rotate the
// ring, scale a box per axis, the square and the outer circle. It stands at
// the median of the selected nodes' origins and moves, turns or stretches the
// whole selection about it, one step to undo. Dragging the body of anything
// selected moves it in every mode. Ctrl while dragging snaps a turn to 15
// degrees and a stretch to tenths. Editor-only; the editor puts it on the
// active node.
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

  // The editor's whole selection, which a drag carries with this node.
  void setSelection(std::vector<std::string> objectIds);
  void setMode(PhTransformGizmoMode mode);
  PhTransformGizmoMode mode() const;
  // Where the handles stand: the median of the selected nodes' origins.
  PhVector2f pivot() const;
  bool isDragging() const;
  // What the last press took: kept after the release, so the editor can ask
  // once the press has come back from the scene.
  PhTransformGizmo2dHandle pressedHandle() const;
  // The handle under view pixel (x, y), the bodies left out.
  PhTransformGizmo2dHandle handleAt(float x, float y) const;
  PhCursorShape desiredCursor() const;
  // The one drawn lit up: held, or under the pointer.
  PhTransformGizmo2dHandle highlightedHandle() const;

  void drawGizmo(const PhGizmo2dContext &context) override;
  bool onEvent(const PhEvent &event) override;

protected:
  void onStop() override;

private:
  PhScene2d *scene() const;
};
