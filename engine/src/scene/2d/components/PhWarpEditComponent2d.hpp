#pragma once

#include "PhApi.hpp"
#include "PhShapeEditComponent2d.hpp"
#include <cstdint>
#include <memory>

class PhGpuCommandBuffer;
class PhWarpComponent2d;
class PhWarp2d;

// Edits the warp control grid of a sibling PhWarpComponent2d: draws the control
// lattice + draggable point handles and commits each drag as one undoable
// property edit. Points snap onto the scene's snap lines (Alt disables).
class PH_API PhWarpEditComponent2d : public PhShapeEditComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWarpEditComponent2d();
  ~PhWarpEditComponent2d() override;

  PhWarpEditComponent2d(const PhWarpEditComponent2d &) = delete;
  PhWarpEditComponent2d &operator=(const PhWarpEditComponent2d &) = delete;

  bool hasTarget() const override;
  bool isDragging() const override;
  bool hasSelection() const override;
  PhCursorShape desiredCursor() const override;
  void nudgeSelection(float worldDx, float worldDy) override;

  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;

protected:
  void onStop() override;

  std::vector<PhVector2f> controlPoints() const override;
  void selectPoints(std::vector<int> indices, bool add) override;
  bool onMouseButton(const PhMouseButtonEvent &event) override;
  bool onMouseMove(const PhMouseMoveEvent &event) override;

private:
  PhWarpComponent2d *warpComponent() const;

  // Commits the change since `before` as one undo step. A non-zero mergeKey
  // collapses consecutive commits (e.g. arrow-key repeats) into one.
  void commitWarp(const PhWarp2d &before, uint64_t mergeKey = 0);
};
