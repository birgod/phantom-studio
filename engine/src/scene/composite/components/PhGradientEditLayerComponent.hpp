#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhShapeEditLayerComponent.hpp"

#include <memory>

class PhGpuCommandBuffer;

// The viewport's gradient tool: the places of a gradient on the canvas, where
// they are dragged. Works on the gradients of the node's PhShapeLayerComponent
// and of the fills and lines beside it.
//
// One gradient at a time has all of its handles: where it starts, where it
// ends, how far a round one reaches to its side, and where the colours of a
// radial one start. The others show their ways only, and a press on one takes
// it up. Where several lie on one another, a click there goes on to the next.
//
// The start of a round one is its middle, and takes the whole of it along, as
// dragging the way itself does. Shift has the end turn in steps, and holds what
// moves to one axis; Alt leaves out the snapping. Each drag is one undo step.
class PH_API PhGradientEditLayerComponent : public PhShapeEditLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  enum class Handle { None, Start, End, Focus, Aspect, Way };

  PhGradientEditLayerComponent();
  ~PhGradientEditLayerComponent() override;

  PhGradientEditLayerComponent(const PhGradientEditLayerComponent &) = delete;
  PhGradientEditLayerComponent &
  operator=(const PhGradientEditLayerComponent &) = delete;

  bool hasTarget() const override;
  bool isDragging() const override;
  bool hasSelection() const override { return false; }
  PhCursorShape desiredCursor() const override;
  // The handles are dragged, not nudged.
  void nudgeSelection(float, float) override {}

  // The component whose gradient has its handles, or null.
  PhLayerComponent *edited() const;
  // Where a handle of it is taken hold of, in the node's [0,1] local frame.
  // False where it has no such handle.
  bool handleAt(Handle handle, PhVector2f &local) const;

  // Lets go of what is dragged, where it is: the tool is put away.
  void finish();

  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;

protected:
  void onStop() override;
  void onOwnerChanged() override;

  std::vector<PhVector2f> controlPoints() const override;
  void selectPoints(std::vector<int>, bool) override {}
  bool onMouseButton(const PhMouseButtonEvent &event) override;
  bool onMouseMove(const PhMouseMoveEvent &event) override;
};
