#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhEvent.hpp"
#include <memory>
#include <string>
#include <vector>

class PhScene2d;

// What a press on the move gizmo took hold of.
enum class PhMoveGizmo2dHandle { None, Free, X, Y };

// The editor's move tool in a 2D scene: an arrow along each world axis and a
// square between them, at the active node. Dragging an arrow moves along it,
// the square or the body of any selected node moves freely. The whole
// selection moves together, one step to undo. Editor-only; the editor puts it
// on the active node.
class PH_API PhMoveGizmoComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMoveGizmoComponent2d();
  ~PhMoveGizmoComponent2d() override;

  PhMoveGizmoComponent2d(const PhMoveGizmoComponent2d &) = delete;
  PhMoveGizmoComponent2d &operator=(const PhMoveGizmoComponent2d &) = delete;

  // The editor's whole selection, which a drag moves with this node.
  void setSelection(std::vector<std::string> objectIds);
  bool isDragging() const;
  // What the last press took: kept after the release, so the editor can ask
  // once the press has come back from the scene.
  PhMoveGizmo2dHandle pressedHandle() const;
  // The handle under view pixel (x, y).
  PhMoveGizmo2dHandle handleAt(float x, float y) const;

  void drawGizmo(const PhGizmo2dContext &context) override;
  bool onEvent(const PhEvent &event) override;

protected:
  void onStop() override;

private:
  PhScene2d *scene() const;
};
