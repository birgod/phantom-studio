#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhCursor.hpp"
#include "PhEvent.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <memory>

class PhGpuCommandBuffer;
class PhWarpComponent2d;

// Editor-only overlay that edits the warp control grid of a sibling
// PhWarpComponent2d on the same node. Mirrors PhGizmoComponent2d: registered as
// a priority event handler and drawn as an overlay; mutually exclusive with the
// gizmo via the editor tool mode. Draws the control lattice + draggable point
// handles and commits each drag as one undoable property edit.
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

  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;
  bool onEvent(const PhEvent &event) override;

protected:
  void onStop() override;

private:
  PhWarpComponent2d *warpComponent() const;

  // [0,1] node-local control space <-> viewport pixels.
  PhVector2f localToViewport(const PhVector2f &local) const;
  PhVector2f viewportToLocal(float vpX, float vpY) const;

  // Returns the grid index of the control point under the cursor, or -1.
  int hitTest(const PhVector2f &vpMouse) const;

  bool onMouseButton(const PhMouseButtonEvent &e);
  bool onMouseMove(const PhMouseMoveEvent &e);
};
