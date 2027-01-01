#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhShapeEditLayerComponent.hpp"

#include <memory>
#include <optional>

class PhGpuCommandBuffer;

// The viewport's gradient tool: the places and the colours of a gradient on the
// canvas, where they are dragged. Works on the gradients of the node's
// PhShapeLayerComponent and of the fills and lines beside it, or on those of
// its PhTextLayerComponent: of its letters, and of the lines around them.
//
// One gradient at a time has all of its handles: where it starts, where it
// ends, how far a round one reaches to its side, and where the colours of a
// radial one start. The others show their ways only, and a press on one takes
// it up. Where several lie on one another, a click there goes on to the next.
// One that goes over each line or letter of a text is shown on the first of
// them.
//
// Its colours lie beside the way, or around the rim of an angular one. Two
// clicks on the way, or on that rim, make one there, two on a colour ask for
// another, and Delete takes the chosen one away.
//
// The start of a round one is its middle, and takes the whole of it along, as
// dragging the way itself does. Shift has the end turn in steps, and holds what
// moves to one axis and a colour to twentieths; Alt leaves out the snapping.
// Each drag is one undo step.
class PH_API PhGradientEditLayerComponent : public PhShapeEditLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  enum class Handle { None, Start, End, Focus, Aspect, Way, Stop };

  PhGradientEditLayerComponent();
  ~PhGradientEditLayerComponent() override;

  PhGradientEditLayerComponent(const PhGradientEditLayerComponent &) = delete;
  PhGradientEditLayerComponent &
  operator=(const PhGradientEditLayerComponent &) = delete;

  bool hasTarget() const override;
  bool isDragging() const override;
  // Whether one of the colours is chosen.
  bool hasSelection() const override;
  PhCursorShape desiredCursor() const override;
  size_t highlighted() const override;
  // The handles are dragged, not nudged.
  void nudgeSelection(float, float) override {}

  // The component whose gradient has its handles, or null.
  PhLayerComponent *edited() const;
  // Where a handle of it is taken hold of, in the node's [0,1] local frame.
  // False where it has no such handle.
  bool handleAt(Handle handle, PhVector2f &local) const;

  // The same of its colours, in their order, and which of them is chosen: -1 is
  // none.
  bool stopAt(int stop, PhVector2f &local) const;
  int selectedStop() const;
  // Takes the chosen colour away, unless only two are left.
  void removeSelection() override;

  // The colour that another one was asked for, once.
  std::optional<PhColor> takeColorRequest();
  // The answer, which may be late: nothing is done if that colour is not there
  // any more.
  void answerColorRequest(const PhColor &color);

  // The mouse has left the view: nothing is under it.
  void leave();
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
  bool onDoubleClick(const PhVector2f &viewportMouse) override;
};
